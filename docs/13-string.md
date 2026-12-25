# Step 13：WTF::String

> tag: `step-13-string`

## 本步新增

| 文件 | 作用 | 对应 Chromium |
| --- | --- | --- |
| `wtf/text/wtf_string.h/.cc` | Blink 中最常用的字符串类型 | `wtf/text/wtf_string.h/.cc` |
| `tests/string_test.cc` | 单元测试 | `wtf/text/wtf_string_test.cc` |

另外，`string_view.h` 新增了 `StringView(const String&)` 的声明，定义放在 `wtf_string.h` 中，这样 `string_view.h` 不需要包含 `wtf_string.h`，从而打破循环包含。

## 1. String 就是一个指针

```cpp
class String {
  scoped_refptr<StringImpl> impl_;   // 唯一成员
};
static_assert(sizeof(String) == sizeof(void*));
```

| 操作 | 代价 |
| --- | --- |
| 拷贝 | 引用计数加 1（非原子 `++`） |
| 移动 | 指针转移 |
| 按值传参或返回 | 同拷贝或移动，**不会拷贝字符** |
| `==` | 先比较指针，再比较哈希（若都已缓存），最后才逐字比较 |

因为 `StringImpl` 不可变，多个 `String` 共享同一块字符不会有任何问题。这就是 Blink 选择**不可变 + 引用计数**而不是 `std::string` 的**可变 + SSO** 的原因：DOM 中同一个字符串（属性值、标签名、CSS 值）会被大量复制和传递，而真正的修改很少。

## 2. null 与 empty

```cpp
String a;        // null：impl_ == nullptr
String b("");    // empty：impl_ == StringImpl::Empty()（静态单例）
a.empty() && b.empty();   // 都为 true
a.IsNull() != b.IsNull(); // 但只有 a 是 null
a != b;                   // null 不等于 ""
```

这一区分对应 Web IDL 中的 `DOMString?`：`null` 与 `""` 是两个不同的值。例如 `element.getAttribute("x")` 在属性不存在时返回 null，而属性值为空时返回 ""。

## 3. "修改"操作：无变化时零分配

由于不可变，`LowerASCII`、`Replace`、`StripWhiteSpace` 等操作都会返回新的 `String`。但它们都有一个重要的优化：**如果结果与原串相同，就直接返回 `*this`**，只增加一次引用计数，不分配内存。

| 方法 | 快路径判断 |
| --- | --- |
| `LowerASCII` | `StringImpl::IsLowerASCII()`，结果缓存在 flags 中，第二次调用为 O(1) |
| `UpperASCII` | 扫描一遍，若没有小写字母就返回自身 |
| `StripWhiteSpace` / `SimplifyWhiteSpace` | 首尾没有空白，或折叠后内容相同 |
| `Replace(c, c')` | `find(c) == kNotFound` |
| `Replace(pattern, r)` | 没有任何匹配 |
| `Substring(0)` / `Right(n >= len)` | 覆盖整串 |

测试 `CaseConversionReturnsSelfWhenUnchanged` 用 `Impl()` 指针相等验证了这一点。

在真实网页中，绝大部分标签名、属性名本来就是小写，所以 `LowerASCII()` 几乎总是走快路径。

## 4. 8 位 / 16 位的自动选择

| 操作 | 结果位宽 |
| --- | --- |
| `LowerASCII` 等逐字符映射 | 与原串相同 |
| `Replace('-', U'中')`（8 位串） | **升级**为 16 位 |
| `Replace(pattern, 16 位 replacement)` | 16 位 |
| `FromUTF8`（全 ASCII） | 8 位，直接逐字节拷贝，不解码 |
| `FromUTF8`（含非 ASCII） | 先解码成 UTF-16，再用 `Create8BitIfPossible` 尽量**收窄**为 8 位 |

例如 `"café"` 的 UTF-8 编码为 5 字节，解码后 `é = U+00E9 <= 0xFF`，最终仍然存成 4 字节的 Latin-1。

## 5. 算法细节

### 5.1 单字符查找

8 位串用 `memchr`（libc 中由 SIMD 实现）；查找 `> 0xFF` 的字符时，8 位串直接返回 `kNotFound`，因为它不可能出现。

### 5.2 子串查找：字符和作为滚动哈希

Blink 的 `StringImpl::Find` 没有使用 KMP 或 Boyer-Moore，而是使用了一个极其简单的滚动哈希：

```
hash(window) = window 中所有字符之和
右移一格：hash += 新进入的字符；hash -= 移出的字符
只有 hash 相等时才调用 EqualChars 逐字比较
```

- 优点：每步只需一次加法和一次减法，没有预处理，也没有额外内存，对短模式（网页中的绝大多数情况）非常快。
- 缺点：容易碰撞（`"abc"` 和 `"acb"` 的和相同），最坏情况是 O(n·m)。测试 `FindString` 专门覆盖了这种碰撞情况。

查找通过 `StringView::VisitCharacters` 实现了 **8 位 × 16 位** 的四种组合，每种组合都会实例化成一个独立的模板函数，因此内层循环中没有任何位宽分支。

### 5.3 Replace(pattern, replacement)：两遍算法

1. 第一遍：收集所有匹配位置，从而精确算出结果长度。
2. 只调用**一次** `CreateUninitialized`，第二遍依次拷贝"间隔段 + replacement"。

这避免了 `std::string` 风格的反复 `append` 和扩容。

### 5.4 数字转换

| 方向 | 实现 |
| --- | --- |
| 整数 → String | 手写，从缓冲区尾部向前写入；对 `INT_MIN` 先转成无符号再取负，避免未定义行为 |
| double → String | C++17 `std::to_chars`：最短且可精确往返的表示（Ryu 算法）。Blink 使用的是 V8 的 `DoubleToStringConverter`，思路相同 |
| String → 整数 | 允许首尾空白和正负号；每一步检查 `value > (limit - digit) / 10` 以防溢出；任何失败都会返回 `0` 并设置 `*ok = false` |
| String → double | 先去掉空白，再调用 `std::from_chars`；拒绝 `inf`/`nan` 这类字母形式 |

## 6. 作为哈希表的键

```cpp
template <>
struct HashTraits<String> : GenericHashTraitsBase<String> {
  kEmptyValueIsZero = true;                 // 空值是 null String，即全 0，可以直接 memset 建表
  kSafeToCompareToEmptyOrDeleted = false;   // 见下文
  GetHash(s)  -> s.Impl()->GetHash();       // 哈希缓存在 StringImpl 中，只计算一次
  墓碑        -> impl_ == (StringImpl*)-1
};
```

**踩坑记录**：一开始没有设置 `kSafeToCompareToEmptyOrDeleted = false`。结果 Debug 构建中 `HashTable::CheckKey` 会拿键去和墓碑比较，`operator==` 解引用了 `(StringImpl*)-1`，导致崩溃。Blink 的 `HashTraits<String>` 同样把它设为 false。这说明 Traits 中的每个"小开关"都对应着某种真实的约束。

此外，`VectorTraits<String>` 继承自 `SimpleClassVectorTraits`。String 只是一个指针，所以 `Vector<String>` 扩容时可以直接 `memcpy` 搬运，而不必逐个调用移动构造和析构。

## 7. 线程

`StringImpl` 的引用计数是**非原子**的（这是性能上的关键选择，见 Step 12），所以一个 `StringImpl` 不能同时被两个线程持有。跨线程传递字符串时需要：

```cpp
String s2 = s.IsolatedCopy();   // 深拷贝：新的 StringImpl，引用计数为 1
DCHECK(s2.IsSafeToSendToAnotherThread());
PostTask(other_thread, std::move(s2));
```

`IsSafeToSendToAnotherThread()` 在以下任一情况为真：null、静态串（不计数）、或者"唯一引用且不是 AtomicString"。AtomicString 不行，因为它还被本线程的 AtomicStringTable 引用（Step 14）。

## 8. 与 Blink 的差异

| Blink | mini-wtf |
| --- | --- |
| 算法实现在 `StringImpl`（如 `StringImpl::Replace`），`String` 只是转发 | 直接实现在 `wtf_string.cc` 中，基于 `StringView::VisitCharacters`，便于阅读 |
| `String::Format`、`NumberToStringFixedPrecision` 等 | 未实现 |
| `Utf8(UTF8ConversionMode)` 有三种模式 | 只实现了 lenient 模式（孤立代理编码为 U+FFFD） |
| 拼接通过 `StringConcatenate` 或 `operator+` 模板 | 在 Step 15 中用 `StringBuilder` 完成 |

## 9. 测试要点

- `NullVersusEmpty`、`CopyIsRefCountOnly`：基础语义。
- `FindString`：覆盖滚动哈希碰撞，以及 8/16 位混合。
- `CaseConversionReturnsSelfWhenUnchanged`、`WhiteSpace`、`ReplaceChar`：验证"无变化时返回自身"。
- `StringToInt`：`INT_MIN`、溢出、仅有符号、尾部垃圾、非 ASCII 数字。
- `StringToDouble`：`Number(d).ToDouble() == d` 的往返测试。
- `FromUTF8`：ASCII 快路径、Latin-1 收窄、代理对、截断、非法字节，以及 lenient 模式。
- `AsHashKey`：`HashMap<String, int>` 中 8 位和 16 位的同内容串是同一个键。
- `NoLeaks`：通过 BufferPartition 的分配计数，确认所有临时对象都已释放。
