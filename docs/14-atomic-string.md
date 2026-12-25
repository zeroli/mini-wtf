# Step 14：AtomicString 与 AtomicStringTable

> tag: `step-14-atomic-string`

## 本步新增 / 修改

| 文件 | 作用 | 对应 Chromium |
| --- | --- | --- |
| `wtf/text/atomic_string_table.h/.cc` | 每线程一张的字符串驻留表 | `wtf/text/atomic_string_table.h/.cc` |
| `wtf/text/atomic_string.h/.cc` | 驻留字符串类型 | `wtf/text/atomic_string.h/.cc` |
| `wtf/text/string_impl.h/.cc` | 新增 `SetHash()`；`Destroy()` 中先把原子串从表中摘除 | 同名 |
| `wtf/text/string_view.h` | 新增 `StringView(const AtomicString&)` | 同名 |
| `tests/atomic_string_test.cc` | 单元测试 | `atomic_string_test.cc` |

## 1. 为什么需要 AtomicString

DOM 和 CSS 中充满了**重复且被反复比较**的名字，例如 `div`、`class`、`href`、`click`、`color`……

```cpp
if (element.tagName() == "div") ...          // String：逐字比较
if (element.TagQName() == html_names::kDiv)   // AtomicString：比较一个指针
```

AtomicString 的不变式是：**同一线程中，内容相同的 AtomicString 一定指向同一个 StringImpl**。由此得到：

| 操作 | String | AtomicString |
| --- | --- | --- |
| `a == b` | O(n) 比较内容（有哈希短路） | **O(1)，只比较指针** |
| 作为哈希键 | 哈希已缓存；相等判断要比内容 | 哈希已缓存；**相等判断只比指针** |
| 内存 | 每份拷贝各自分配 | 同一个名字在本线程只存一份 |
| 构造 | 一次分配 | 计算哈希 + 查表；**命中时不分配** |

所以 Blink 的原则是：标签名、属性名、CSS 属性名、事件类型等会被反复比较或用作键的字符串，用 AtomicString；文本节点内容这类只用一两次的字符串，用 String。

## 2. 表的设计：弱引用 + 析构时摘除

```
 AtomicString a ──┐
 AtomicString b ──┼──> StringImpl "div" (ref=3, IsAtomic)  <── 表中的原始指针（不计数）
 String s ────────┘
```

- 表是 `HashSet<StringImpl*, TableTraits>`，存放**原始指针，不持有引用**。
- 表按**内容**哈希与比较（`TableTraits::GetHash/Equal` 解引用 StringImpl）。
- 最后一个引用释放时：

```cpp
void StringImpl::Destroy() const {
  if (IsAtomic())
    AtomicStringTable::Instance().Remove(this);   // 先摘除
  this->~StringImpl();
  Partitions::BufferFree(this);
}
```

这样，表中既不会有悬空指针，也不会因为"表还引用着"而导致字符串永不释放。这正是 Blink 的做法。测试 `RemovedFromTableWhenLastRefDies` 验证了：只要还有一个普通 `String` 引用着该 StringImpl，它就留在表中；最后一个引用消失后，表的大小恢复原值。

**踩坑记录**：`TableTraits` 的 `Equal` 会解引用指针，所以同样必须设置 `kSafeToCompareToEmptyOrDeleted = false`，原因和 Step 13 的 `HashTraits<String>` 相同。

## 3. HashTranslator：命中时零分配

如果"先构造一个 StringImpl 再查表"，那么即使命中，也白白分配并释放了一次。Blink 使用 Step 08 介绍的 **HashTranslator**，直接用原始数据查找：

| Translator | 查找键 | GetHash | Equal | Translate（仅未命中时调用） |
| --- | --- | --- | --- | --- |
| `BufferTranslator` | `LChar*`/`UChar*` + 长度 | 预先算好 | `Equal(impl, chars, len)` | 创建 StringImpl；16 位输入尽量收窄成 8 位 |
| `UTF8Translator` | UTF-8 字节 | `CalculateStringHashAndLengthFromUTF8MaskingTop8Bits` | `EqualLatin1WithUTF8` / `EqualUTF16WithUTF8` | 转码后创建 |
| `ImplTranslator` | 已有的 `StringImpl*` | `impl->GetHash()` | 比较内容 | **直接把该 impl 放进表里**（零拷贝） |
| `ViewTranslator` | `StringView` | `view.GetHash()` | `EqualStringView` | 无（只用于 `WeakFind`） |

几个关键点：

1. **UTF-8 直接查表**。Step 11 中的 `CalculateStringHashAndLengthFromUTF8MaskingTop8Bits` 只扫描一遍，就同时完成了合法性校验、计算"转码后 UTF-16 串的哈希"以及计算 UTF-16 长度。这个哈希与 `StringImpl::GetHash()` 完全一致，所以命中时**既不转码也不分配**。测试 `FromUTF8` 中，`"caf\xC3\xA9"`（UTF-8）与 `"caf\xE9"`（Latin-1）命中了同一个实例。
2. **`SetHash()`**。查表时已经算好了哈希，Translate 新建 StringImpl 后直接写入，避免第二次计算。Debug 构建下会用 `HashSlowCaseForVerification()` 校验写入值的正确性。
3. **引用计数的交接**。`BufferTranslator` 和 `UTF8Translator` 用 `Create(...).release()` 新建对象，引用计数为 1，这一个引用交给调用方，所以新条目要用 `AdoptRef`。`ImplTranslator` 放入的是调用方已经持有的对象，因此只需普通地加 1。

**踩坑记录**：最初让 `ImplTranslator` 先 `AddRef()` 再统一使用 `AdoptRef`，结果触发了 `AdoptRef` 中 `DCHECK(HasOneRef())`。这说明 "AdoptRef 只能用于刚创建的对象" 这条 DCHECK（Step 04）确实能抓到真实错误。

测试 `LookupHitDoesNotAllocate` 和 `AtomizingStringIsZeroCopy` 用 BufferPartition 的分配计数验证了以上两条零分配路径。

## 4. 每线程一张表

```cpp
AtomicStringTable& AtomicStringTable::Instance() {
  DEFINE_STATIC_LOCAL(ThreadSpecific<AtomicStringTable>, tables, ());
  return *tables;
}
```

为什么不用一张全局表加锁？

- StringImpl 的引用计数是**非原子**的（Step 12），原子串本来就不能跨线程共享。
- 每线程一张表，查找时无需任何同步。Blink 主线程的表承担了绝大部分工作。

由此带来几条规则（都有对应测试）：

| 规则 | 测试 |
| --- | --- |
| 不同线程中，同样内容得到**不同**的实例 | `PerThreadTables` |
| 原子串必须在创建它的线程上释放，因为 `Destroy` 会访问 `Instance()` | （约定） |
| 线程退出时表被销毁：仍然存活的原子串会被 `UnsetIsAtomic()`，之后可以安全释放 | `OutlivesThreadTable` |
| 静态空串存在于每张表中，且其原子标志**永不清除**（它被所有线程共享） | `OutlivesThreadTable`、`NullAndEmpty` |

`EmptyAtom()` 引用的是静态空串（不计数、永不释放），因此可以被所有线程共享。这对应 Blink 的 `g_empty_atom`。

> 第 4 节依赖于 ThreadSpecific 在线程退出时可靠地运行析构函数。开发本步时，发现 MinGW 的 `thread_local` 析构存在问题，因此先提交了一个修复（tag `step-13a-fix-thread-specific`，见 [02-threading.md](02-threading.md)）。

## 5. AtomicString 的接口

- 只有一个成员 `String string_`，所以 `sizeof(AtomicString) == sizeof(void*)`。
- `operator const String&()` 是零开销转换，因为两者共享同一个 StringImpl。
- `LowerASCII()`：若 `IsLowerASCII()`（缓存的标志）为真，直接返回自身，不查表。否则转换后再原子化。
- `WeakFind(view)`：只查找、不插入。用于判断"这个名字是否出现过"，例如在查询属性之前先确认名字存在，避免为一次失败的查找污染表。
- `HashTraits<AtomicString>`：`GetHash` 直接取 `ExistingHash()`，因为原子化时哈希必然已经计算好；`Equal` 只比较指针。

比较运算的重载规则：

```cpp
AtomicString == AtomicString   // 指针比较
AtomicString == String         // 内容比较
AtomicString == "literal"      // 内容比较（StringView，不分配）
```

## 6. 与 Blink 的差异

| Blink | mini-wtf |
| --- | --- |
| 静态字符串表（`AllStaticStrings`），启动时把 `html_names` 等预先放入每张表 | 只有静态空串 |
| `AtomicString` 构造的 fast path 会内联检查 `IsAtomic` | 在 `AtomicStringTable::Add` 中检查 |
| 主线程的表通过 `WTFThreadData` 缓存，访问更快 | 通过 `ThreadSpecific` 访问（Step 02） |
| `AtomicString::LowerASCII` 等可以携带 `AtomicStringUCharEncoding` 提示 | 未实现 |
| `Remove` 时直接按指针在表中查找 | 按内容查找（同一内容在表中只有一个实例，所以结果相同） |
