# Step 12：StringImpl 与 StringView

> tag: `step-12-string-impl`

## 本步新增

| 文件 | 作用 | 对应 Chromium |
| --- | --- | --- |
| `wtf/text/string_impl.h/.cc` | 不可变、引用计数、尾随分配的字符串存储 | `wtf/text/string_impl.h/.cc` |
| `wtf/text/string_view.h/.cc` | 非拥有的字符串视图 | `wtf/text/string_view.h/.cc` |

`WTF::String`（Step 13）只是一个 `scoped_refptr<StringImpl>`；真正的设计都在 `StringImpl` 里。

## 1. 内存布局：一次分配

```
           StringImpl（12 字节）                    尾随字符
+-------------+-------------+--------------------+---------------------+
| ref_count_  | length_     | hash_and_flags_    | 'h' 'e' 'l' 'l' 'o' |
| uint32      | uint32      | atomic<uint32>     | LChar[length]       |
+-------------+-------------+--------------------+---------------------+
                             低 24 位: 哈希
                             高  8 位: 标志
```

对比 `std::string`：

| | `std::string` | `StringImpl` |
| --- | --- | --- |
| 对象大小 | 32 字节（libstdc++） | `String` 只是 8 字节指针 |
| 拷贝 | 深拷贝（或 SSO 内联） | 引用计数 +1 |
| 分配次数 | 超出 SSO 时一次（对象本身在栈/别的对象里） | 头部 + 字符一次 |
| 字符宽度 | 固定 `char` | 8 位或 16 位，按内容选 |
| 哈希 | 每次重算 | 缓存 |

**尾随分配**：`Partitions::BufferMalloc(sizeof(StringImpl) + length * sizeof(CharType))`，
再用 placement new 在开头构造头部；字符地址就是 `this + 1`。少一次分配、少一次指针跳转，
头部与字符大概率在同一个 cache line。长度计算带溢出 `CHECK`——"大长度乘以宽度后回绕成小值"
是字符串库经典的堆溢出漏洞。

## 2. 8 位 / 16 位双存储

Web 上绝大多数文本（HTML 标签、CSS、JS 标识符、URL）都是 ASCII。Blink 统计过：
8 位存储能为字符串节省接近一半内存。

- `Is8Bit()` 由标志位决定；`Characters8()` / `Characters16()` 在 DCHECK 构建下会检查位宽；
- `Create8BitIfPossible(const UChar*, n)`：先 OR 所有字符，高字节为 0 则收窄为 8 位；
- 所有算法都要处理两种宽度——这正是 `StringView::VisitCharacters` 与模板化 `EqualChars`
  存在的原因（见第 6 节）。

## 3. 哈希与标志共用一个原子字

```cpp
static constexpr uint32_t kHashMask               = (1u << 24) - 1;
static constexpr uint32_t kIsAtomic               = 1u << 24;  // 已在 AtomicStringTable 中（Step 14）
static constexpr uint32_t kIs8Bit                 = 1u << 25;
static constexpr uint32_t kIsStatic               = 1u << 26;  // 永不销毁、不计引用
static constexpr uint32_t kAsciiPropertyCheckDone = 1u << 27;
static constexpr uint32_t kContainsOnlyAscii      = 1u << 28;
static constexpr uint32_t kIsLowerAscii           = 1u << 29;
```

- Step 07 的 `StringHasher::HashWithTop8BitsMasked()` 恰好产生 24 位且**永不为 0** 的哈希，
  因此 0 可以表示"尚未计算"——不用额外的标志位；
- 哈希惰性计算：大多数字符串一辈子都不会进哈希表，不必在创建时付出代价；
- **为什么是原子的？** 静态字符串（空串，以及 Step 14 的静态 AtomicString）被所有线程共享，
  多个线程可能同时第一次调用 `GetHash()`。它们算出的值完全相同，用 `fetch_or` 合并，
  无需加锁，也不会丢失其他标志位。测试 `ConcurrentLazyHashOnSharedStaticString` 演示了这一点；
- `ContainsOnlyASCIIOrEmpty()` / `IsLowerASCII()` 同理惰性计算并缓存：
  Step 13 的 `LowerASCII()` 发现 `IsLowerASCII()` 为真时直接返回自身，不分配。

## 4. 引用计数与静态字符串

```cpp
void AddRef() const  { if (IsStatic()) return; ++ref_count_; }
void Release() const { if (IsStatic()) return; if (--ref_count_ == 0) Destroy(); }
```

- 普通字符串的计数**不是原子的**：Blink 的字符串是线程绑定的，非原子自增比原子操作快一个数量级；
  需要跨线程时用 `IsolatedCopy()` 深拷贝（Step 13）；
- 静态字符串跳过计数，所以能安全地被多线程共享；
- 空串是两个静态单例（8 位 / 16 位）。所有长度为 0 的 `Create` 都返回它们，**空串永不分配**；
- 静态空串用"对齐的原始字节 + placement new + 函数内 static"构造，永不析构。
  Blink 在 `WTF::Initialize()` 中创建它们；这里用函数内 static 获得线程安全的一次性初始化，
  测试无需先调用 `Initialize()`；
- `StringImpl` 满足 Step 04 的 `scoped_refptr` / `AdoptRef` 接口（`AddRef`、`Release`、`HasOneRef`、`Adopted`），
  不需要继承 `RefCounted`——因为它要自定义销毁方式（析构 + `BufferFree`，而非 `delete`）。

## 5. 相等比较

```cpp
bool Equal(const StringImpl* a, const StringImpl* b) {
  if (a == b) return true;                         // 同一对象（共享很常见）
  if (a->length() != b->length()) return false;
  if (a->HasHash() && b->HasHash() && a->ExistingHash() != b->ExistingHash())
    return false;                                  // 两边都有缓存哈希：O(1) 排除
  ...逐字符比较，8/16 位组合各自展开...
}
```

`EqualChars<A, B>` 在两侧宽度相同时退化为 `memcmp`（会被优化成向量化比较），
宽度不同时逐字符比较。

## 6. StringView：无分配的参数类型

```cpp
void Foo(const StringView& s);
Foo(string_impl);          // 来自 StringImpl
Foo("literal");            // 来自字面量，不分配
Foo(StringView(buf, n));   // 来自缓冲区
Foo(StringView(s, 3, 2));  // 子串视图，不分配
```

**位宽技巧**：`StringView` 只有三个字段 `impl_ / bytes_ / length_`，`impl_` 永不为空：

| 来源 | `impl_` 指向 |
| --- | --- |
| `StringImpl* s` | `s` 本身 |
| `const LChar*` / `const char*` | 静态 8 位空串 |
| `const UChar*` | 静态 16 位空串 |

于是 `Is8Bit()` 就是 `impl_->Is8Bit()`，不需要额外字段。而当视图来自 `StringImpl` 且覆盖全串时，
`SharedImpl()` 能把它零拷贝地"还原"为原字符串：`ToImpl()` 只在必要时才拷贝。

`IsNull()`（`bytes_ == nullptr`）与 `empty()`（长度为 0）是两回事：`StringView()` 是 null，
`StringView("")` 是 empty 但非 null，二者不相等。这对应 Web 平台里 `null` 与 `""` 的区别。

`VisitCharacters(f)` 把 8/16 位的分支集中到一处，调用者写一个泛型 lambda 即可：

```cpp
view.VisitCharacters([](const auto* chars, wtf_size_t n) { return CharactersAreAllASCII(chars, n); });
```

`EqualStringView` 嵌套两层 `VisitCharacters` 完成"双重分派"，自动展开出 4 种组合。

## 7. 测试（`tests/string_impl_test.cc`）

- `sizeof(StringImpl) == 12`；字符地址等于 `this + 1`；用 Buffer 分区统计验证**只有一次分配**、释放后无泄漏；
- 空串是静态单例，反复 AddRef/Release 计数不变；
- 引用计数共享存储；
- 哈希惰性、缓存、8/16 位一致、只占 24 位、与标志位互不干扰；4 线程并发计算静态串哈希；
- `Create8BitIfPossible`、ASCII 属性缓存；
- 跨位宽相等、大小写不敏感比较、哈希快速排除；
- `Substring` 覆盖全串时共享自身；
- StringView：null / empty 区分、位宽技巧、`SharedImpl` 零拷贝、子视图、哈希一致；
- DCHECK：错误位宽访问、越界下标。

## 与 Chromium 的差异

- Blink 的 `StringImpl` 还有静态字符串表（`CreateStatic`）、`IsolatedCopy`、
  外部缓冲区字符串、与 V8 的字符串共享等；
- Blink 在 DCHECK 构建下用 `RefCountVerifier` 检查跨线程误用，这里省略；
- Blink 的 `StringView` 还能从 `String`/`AtomicString` 构造——Step 13/14 会加上。
