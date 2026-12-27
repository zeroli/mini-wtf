# Step 15：StringBuilder

> tag: `step-15-string-builder`

## 本步新增 / 修改

| 文件 | 作用 | 对应 Chromium |
| --- | --- | --- |
| `wtf/text/string_builder.h/.cc` | 可增长的字符串拼接器 | `wtf/text/string_builder.h/.cc` |
| `wtf/text/integer_to_string_conversion.h` | 在栈上把整数格式化为字符 | `wtf/text/integer_to_string_conversion.h` |
| `wtf/dtoa.h/.cc` | 在栈上把 double 格式化为最短往返表示 | `wtf/dtoa.h`（Blink 内置 double-conversion） |
| `wtf/text/wtf_string.cc` | `String::Number()` 改用上面两个工具，去掉重复代码 | 同名 |
| `tests/string_builder_test.cc` | 单元测试 | `string_builder_test.cc` |

## 1. 为什么需要 StringBuilder

`String` 不可变。用 `s = s + piece` 循环拼接 n 段，每次都要分配新 StringImpl 并拷贝全部已有内容，总代价 **O(n²)**。
StringBuilder 在一个按比例增长的缓冲区（`Vector`，每次至少增长 25%）中追加，摊还 **O(1)**，最后一次性产出 `String`。

## 2. 内存布局

```cpp
class StringBuilder {
  String string_;                 // 快路径的内容 / ToString() 缓存
  union {
    Vector<LChar, 16> buffer8_;   // 8 位缓冲区（带 16 字符内联存储）
    Vector<UChar, 16> buffer16_;  // 16 位缓冲区（带 16 字符内联存储）
  };
  wtf_size_t length_;
  bool is_8bit_;
  bool has_buffer_;               // union 中是否有活跃成员
};
```

- 两种缓冲区**不会同时存在**，用 `union` 共享空间。union 成员不会自动构造/析构，
  所以由 `CreateBuffer8/16()` 用 placement new 构造，`ClearBuffer()` 手动调用析构函数，
  `has_buffer_ + is_8bit_` 两个标志说明当前是哪个成员活跃——这是一个手写的 tagged union。
- 内联容量 16：`"hello world 42"` 这样的短串拼接**完全不访问堆**（测试 `ShortStringsStayInInlineBuffer` 用分配计数验证）。

## 3. 四个关键优化

### 3.1 单字符串快路径（零拷贝）

很多调用点最终只追加了一个 String（例如条件分支只走了一支）。此时：

```cpp
StringBuilder sb;
sb.Append(some_string);      // 不建缓冲区：string_ = some_string，仅 +1 引用计数
String r = sb.ToString();    // 直接返回同一个 StringImpl
```

只有当第二次追加发生时，`CreateBuffer8/16()` 才把 `string_` 的内容拷进缓冲区。
`Append(const StringBuilder&)`、`ToAtomicString()`、`Resize()`、`Substring()` 都对这条路径做了专门处理，
例如 `ToAtomicString()` 可以把这个现成的 StringImpl **直接放进 AtomicStringTable**（Step 14 的零拷贝原子化）。

### 3.2 8 位优先，按需升级

Web 上绝大多数文本是 Latin-1。builder 起初使用 `LChar` 缓冲区：

| 追加内容 | 8 位 builder 的行为 |
| --- | --- |
| 8 位 StringView / `const char*` / `LChar` | 留在 8 位 |
| `UChar c` 且 `c <= 0xFF` | 窄化为 LChar，留在 8 位 |
| `UChar c > 0xFF` / 16 位 StringView | **一次性**把已有内容加宽拷入 `UChar` 缓冲区，此后保持 16 位 |

与 Blink 相同，追加 16 位 StringView 时**不扫描**内容是否其实全都 `<= 0xFF`——扫描的代价落在每一次追加上，
而升级只发生一次。若事先知道结果是 16 位，可调用 `Reserve16BitCapacity()` 直接建立 UChar 缓冲区，省掉升级拷贝。

### 3.3 ToString() 结果缓存

有缓冲区时，`ToString()` 必须从 `Vector` 拷贝出一个 `StringImpl`（Vector 不是 StringImpl，无法转交所有权）。
结果存回 `string_`，连续调用只拷一次；任何追加都会让缓存失效。

**一个细节：缓存要在追加"之后"才清空。** 考虑自引用追加：

```cpp
sb.Append(String::FromUTF8("self"));  // 快路径：内容只在 string_ 里
sb.Append(sb.View());                 // View 指向 string_ 的字符
```

若 `CreateBuffer8()` 拷完内容就立刻 `string_ = String()`，StringImpl 被释放，`View()` 悬空，随后的 `buffer8_.Append()` 读已释放内存。
因此实现中 `CreateBuffer8/16()` 保留 `string_`（此刻它仍与缓冲区内容一致，是合法缓存），由 `Append` 在写入完成后再清空。
源数据在缓冲区内部、追加触发扩容的情况，则由 Step 05 中 `Vector::Append` 的别名修正（`ExpandCapacity(n, ptr)`）处理。

### 3.4 数字直接格式化进缓冲区

`sb.AppendNumber(42)` 如果写成 `sb.Append(String::Number(42))`，会多一次 StringImpl 分配和释放。
本步提取了两个栈上格式化工具，`StringBuilder` 和 `String::Number` 共用：

**`IntegerToStringConverter<T>`**：在栈上的定长字符数组里**从后往前**逐位写入：

```cpp
static constexpr int kBufferSize = std::numeric_limits<T>::digits10 + 2;  // digits10+1 位数字，再加负号
LChar buffer_[kBufferSize];
// 用无符号绝对值计算：-INT_MIN 在有符号类型中会溢出，转为无符号后 0u - x 是良定义的
```

**`NumberToString(double, NumberToStringBuffer&)`**：`NaN`、`Infinity`、`-Infinity`，`±0` 输出 `"0"`，
其余交给 C++17 `std::to_chars`——它保证输出**能精确往返的最短表示**（Blink 使用 Google 的 double-conversion 库，目标相同）。

两者都返回 `StringView`/长度，`StringBuilder` 直接把字符追加进缓冲区，全程没有临时 String。

## 4. API 速览

```cpp
StringBuilder sb;
sb.Append("width: ");
sb.AppendNumber(12.5);
sb.Append("px");
sb.AppendCodePoint(0x1F600);       // 超出 BMP：追加代理对
String css = sb.ToString();        // 结果缓存
AtomicString key = sb.ToAtomicString();
String moved = sb.ReleaseString(); // 取出并清空
```

| 方法 | 说明 |
| --- | --- |
| `Append(...)` | String / AtomicString / StringView / StringBuilder / 字符指针 / 单字符 |
| `AppendNumber(...)` | int / unsigned / int64_t / uint64_t / double |
| `ReserveCapacity` / `Reserve16BitCapacity` | 预分配，避免多次扩容或 8→16 升级 |
| `Resize(n)` | 只能缩短；快路径下等价于 `Substring(0, n)` |
| `View()` / `operator[]` / `Characters8/16()` | 只读访问当前内容，不生成 String |
| `Capacity()` | 无缓冲区（快路径）时为 0 |

## 5. 与 Blink 的差异

- Blink 的 `ToString()` 在空 builder 上返回 `g_empty_string`；本项目返回 `StringImpl::Empty()`，语义相同。
- Blink 的 `AppendNumber(double)` 还有 `AppendNumber(double, precision)` 等变体；此处只保留最短往返格式。
- Blink 还有 `Append(base::span)`、`AppendFormat`（printf 风格）等便捷接口，本项目省略。

## 6. 测试要点

- 空 builder 的 `ToString()` 是空串而非 null。
- 单 String 追加共享同一个 `Impl()`；第二次追加后才拷贝，原字符串不受影响。
- 短串拼接零堆分配（`BufferPartition` 分配计数不变），超过 16 字符才分配一次。
- `UChar <= 0xFF` 不升级；`UChar > 0xFF` 与 16 位 View 升级且内容正确。
- `ToString()` 缓存命中返回同一 Impl，追加后失效。
- `AppendNumber` 覆盖 `INT_MIN`、`INT64_MIN`、`UINT64_MAX`、`-0.0`、`NaN`、`Infinity`，与 `String::Number` 一致。
- 自引用追加 `sb.Append(sb.View())`（快路径和缓冲区扩容两种情况）。
- 1 万次追加的大循环与 `std::string` 结果一致；整体无内存泄漏。
