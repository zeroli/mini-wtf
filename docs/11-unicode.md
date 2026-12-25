# Step 11：Unicode 基础——ASCIICType、ASCII 快速路径与 UTF-8 编解码

> tag: `step-11-unicode`

## 本步新增

| 文件 | 作用 | 对应 Chromium |
| --- | --- | --- |
| `wtf/text/ascii_ctype.h` | 与 locale 无关的 ASCII 分类/大小写/十六进制工具，编译期小写表 | `wtf/text/ascii_ctype.h` |
| `wtf/text/ascii_fast_path.h` | `CharactersAreAllASCII`（按机器字检测）、`CopyLCharsFromUCharSource` | `wtf/text/ascii_fast_path.h` |
| `wtf/text/unicode.h` | 代理对工具、常用字符常量 | ICU `U16_*` 宏、`character_names.h` |
| `wtf/text/utf8.h/.cc` | UTF-8 ⇄ UTF-16 / Latin-1 转换，UTF-8 直接算哈希、直接比较 | `wtf/text/utf8.h/.cc` |

这一步是字符串层（Step 12–15）的地基。Blink 的 WTF 依赖 ICU 处理完整 Unicode；
mini-wtf 不引入 ICU，只实现字符串核心路径真正需要的部分。

## 1. 为什么自己写 ASCIICType

`<cctype>` 有三个问题：

1. **受 locale 影响**：土耳其语 locale 下 `tolower('I')` 得到无点 `ı`；而 HTML 标签名、CSS 关键字、
   URL scheme 都要求"ASCII 大小写不敏感"，必须与 locale 无关；
2. 参数是 `int`，传入负的 `char`（如 UTF-8 字节）是**未定义行为**；
3. 不是 `constexpr`，也不能直接作用于 `UChar`/`UChar32`。

WTF 的版本全部是 `constexpr` 模板。几个位运算小技巧：

```cpp
IsASCIIAlpha(c)  = (c | 0x20) 在 'a'..'z'        // 大写字母 | 0x20 = 小写字母
ToASCIILower(c)  = c | (IsASCIIUpper(c) << 5)    // 无分支：条件为真时置第 5 位
ToASCIIUpper(c)  = c & ~(IsASCIILower(c) << 5)
IsASCIISpace(c)  = c <= ' ' && (c == ' ' || 9 <= c <= 13)  // 大多数字符一次比较即否定
```

注意 `IsASCIIAlpha` 不能只看低 8 位：`U+0141 | 0x20` 的结果仍大于 `'z'`，所以宽字符不会被误判
（测试 `WideCharactersAreNotFolded` 覆盖了这类边界）。

`kASCIICaseFoldTable` 用 C++17 `inline constexpr` 变量在**编译期**生成 256 项小写表，
无需 `.cc` 文件，也没有静态初始化开销。

## 2. 按机器字检测 ASCII

"一段文本是否全为 ASCII"是字符串系统里最热的判断之一（UTF-8 解码能否直接拷贝、
16 位串能否降为 8 位、大小写转换能否走快路径）。

```
朴素：  for c in s: if c >= 0x80: return false        每字符一次比较 + 一次分支

WTF：   bits = 0
        ① 逐字符处理到 8 字节对齐
        ② 每次读 8 字节当作 uint64，bits |= word      无数据相关分支
        ③ 逐字符处理尾部
        return (bits & 0x8080808080808080) == 0       LChar 掩码
                                       0xFF80FF80...  UChar 掩码
```

要点：

- **只在最后判断一次**：循环体没有分支，CPU 流水线不会被预测失败打断；编译器还可以向量化；
- **先对齐**：对齐读取不会跨 cache line，也不会越过页边界读到未映射内存；
- 用 `memcpy` 读一个字，而不是 `reinterpret_cast<const uintptr_t*>`：后者违反严格别名规则，
  `memcpy` 在 -O2 下会被编译成同一条 load 指令；
- UChar 掩码 `0xFF80` 同时检查高字节，所以 `U+0100`（低字节为 0）也能被识别为非 ASCII。

测试对 0..7 的起始偏移 × 0..48 的长度 × 每个位置放一个非 ASCII 字符做了穷举，
确保三段代码的每个边界都被覆盖，并在末尾放哨兵确认没有越界读取。

## 3. UTF-16 代理对

```
U+1F600 😀
  - 0x10000 = 0x0F600 = 0000 1111 0110 0000 0000（20 位）
  高 10 位 0x03D → lead  = 0xD800 + 0x03D = 0xD83D
  低 10 位 0x200 → trail = 0xDC00 + 0x200 = 0xDE00
```

`ToSupplementary(lead, trail) = (lead << 10) + trail - 0x35FDC00`——把三个常量合并成一个偏移，
与 ICU 的 `U16_GET_SUPPLEMENTARY` 相同。

JavaScript 字符串允许**孤立代理**（单独的 lead 或 trail），所以 WTF::String 可以保存它们；
只有在转为 UTF-8 时才需要决定如何处理。

## 4. UTF-8 → UTF-16：一个函数拒绝所有非法输入

解码采用 WHATWG Encoding 标准的算法：由首字节决定后续字节数，并**收窄第二个字节的合法范围**：

| 首字节 | 第二字节范围 | 拒绝的是 |
| --- | --- | --- |
| `C2..DF` | `80..BF` | （`C0`、`C1` 作为首字节直接非法：必然过长） |
| `E0` | `A0..BF` | 过长编码（可用 2 字节表示的码点） |
| `ED` | `80..9F` | 编码了代理区 U+D800..U+DFFF |
| `F0` | `90..BF` | 过长编码 |
| `F4` | `80..8F` | 超过 U+10FFFF |
| `F5..FF` | — | 非法首字节 |

为什么要拒绝过长编码？经典安全漏洞：`C0 AF` 是 `/` 的过长形式，若解码器接受它，
路径过滤 `../` 的检查就能被绕过。

**出错时不消费"不合格"的那个字节**——这就是 Unicode 推荐的"最大子部分"替换策略：

```
"a" F0 9F 98 "b"   →  a � b        （截断的 4 字节序列只产生一个 U+FFFD，'b' 不被吞掉）
E0 80              →  � �          （80 不在 A0..BF 内：E0 自成一段，80 再成一段）
```

这与浏览器解码网页的行为一致，测试 `LenientUsesMaximalSubpartReplacement` 逐例验证。

## 5. 双指针推进的流式接口

```cpp
ConversionResult ConvertUTF8ToUTF16(const char** source_start, const char* source_end,
                                    UChar** target_start, UChar* target_end,
                                    bool* is_source_all_ascii = nullptr, bool strict = true);
```

| 返回值 | 含义 | 源指针停在 |
| --- | --- | --- |
| `kConversionOK` | 全部完成 | 末尾 |
| `kSourceExhausted` | 末尾序列不完整（网络分块到达时常见） | 不完整序列的起点 |
| `kTargetExhausted` | 目标空间不足 | 第一个未写出的字符 |
| `kSourceIllegal` | 非法输入（仅 strict） | 非法序列的起点 |

关键保证：**永远不会只写出半个字符**（比如代理对只写了 lead）。调用方扩容或补齐数据后从停下的地方继续即可。

`is_source_all_ascii` 是一个小优化：解码时顺便 OR 所有字节，调用方（Step 13 的
`String::FromUTF8`）发现全是 ASCII 时可改为构造更省内存的 8 位字符串。

## 6. 不转换也能查表：直接从 UTF-8 计算哈希

```cpp
unsigned CalculateStringHashAndLengthFromUTF8MaskingTop8Bits(data, end, data_length, utf16_length);
bool EqualUTF16WithUTF8(...);
bool EqualLatin1WithUTF8(...);
```

Step 07 的 `StringHasher` 以 UTF-16 单元为输入，且 8 位/16 位相同内容的哈希一致。
所以只要边解码边把码点（补充平面拆成代理对）喂给 hasher，就能得到"转码后字符串"的哈希，
再配合 `Equal*WithUTF8` 比较——**整个查找过程零分配、零转码**。
Step 14 的 `AtomicString::FromUTF8` 将借此作为 HashTranslator，命中时直接复用已有字符串。

## 7. UTF-16 → UTF-8 与孤立代理

| 输入 | strict | 非 strict |
| --- | --- | --- |
| 合法代理对 | 4 字节 | 4 字节 |
| 孤立 trail / 后面不是 trail 的 lead | `kSourceIllegal` | `EF BF BD`（U+FFFD） |
| 末尾的孤立 lead | `kSourceExhausted`（可能是被截断的流） | `EF BF BD` |

## 8. 测试（`tests/unicode_test.cc`）

- ASCIICType 对 0..255 全部字节与 "C" locale 的 `<cctype>` 对拍，查表与函数一致；`static_assert` 验证 constexpr；
- ASCII 快路径的偏移 × 长度 × 位置穷举；
- 代理对往返；
- 合法多字节解码、9 类非法输入的 strict 拒绝、最大子部分替换、截断与目标不足的指针位置；
- 每隔 37 个码点采样整个 Unicode 范围做 UTF-16 → UTF-8 → UTF-16 往返；
- UTF-8 直接算出的哈希与"先转 UTF-16 再哈希"一致，ASCII 时与 LChar 哈希一致。

## 与 Chromium 的差异

- Blink 的完整大小写映射、字符属性（`u_charType` 等）来自 ICU，本项目只支持 ASCII 大小写；
- Blink 的 `CopyLCharsFromUCharSource` 有手写 SSE2/NEON 版本，这里依赖编译器自动向量化；
- 新版 Blink 的 UTF-8 接口改用 `base::span`，这里保留经典的双指针形式，便于看清流式语义。
