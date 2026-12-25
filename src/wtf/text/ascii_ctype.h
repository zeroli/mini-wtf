// ASCII 字符分类与大小写转换（对应 Blink wtf/text/ascii_ctype.h）。
//
// 为什么不用 <cctype> 的 isalpha / tolower？
//  1. 它们受 locale 影响：土耳其语 locale 下 tolower('I') 不是 'i'，
//     而 HTML/CSS/URL 规范要求的都是"与 locale 无关的 ASCII 语义"；
//  2. 参数是 int，传入负的 char 是未定义行为；
//  3. 它们不是 constexpr，也不能直接用于 UChar / UChar32。
// 这里全部写成模板，LChar / UChar / UChar32 / char 通用，且均为 constexpr。
#ifndef WTF_TEXT_ASCII_CTYPE_H_
#define WTF_TEXT_ASCII_CTYPE_H_

#include "wtf/assertions.h"
#include "wtf/text/wtf_uchar.h"

namespace WTF {

template <typename CharType>
constexpr bool IsASCII(CharType c) {
  return !(c & ~0x7F);
}

template <typename CharType>
constexpr bool IsASCIIAlpha(CharType c) {
  // 小技巧：c | 0x20 把大写字母映射到小写（'A'=0x41 → 'a'=0x61），一次比较覆盖两种情况。
  return (c | 0x20) >= 'a' && (c | 0x20) <= 'z';
}

template <typename CharType>
constexpr bool IsASCIIDigit(CharType c) {
  return c >= '0' && c <= '9';
}

template <typename CharType>
constexpr bool IsASCIIAlphanumeric(CharType c) {
  return IsASCIIDigit(c) || IsASCIIAlpha(c);
}

template <typename CharType>
constexpr bool IsASCIIHexDigit(CharType c) {
  return IsASCIIDigit(c) || ((c | 0x20) >= 'a' && (c | 0x20) <= 'f');
}

template <typename CharType>
constexpr bool IsASCIIOctalDigit(CharType c) {
  return c >= '0' && c <= '7';
}

template <typename CharType>
constexpr bool IsASCIILower(CharType c) {
  return c >= 'a' && c <= 'z';
}

template <typename CharType>
constexpr bool IsASCIIUpper(CharType c) {
  return c >= 'A' && c <= 'Z';
}

template <typename CharType>
constexpr bool IsASCIIPrintable(CharType c) {
  return c >= ' ' && c <= '~';
}

// 空白：' '、\t、\n、\v、\f、\r。先用 c <= ' ' 过滤掉绝大多数字符，只需一次比较。
template <typename CharType>
constexpr bool IsASCIISpace(CharType c) {
  return c <= ' ' && (c == ' ' || (c <= 0xD && c >= 0x9));
}

// 无分支大小写转换：(条件) << 5 得到 0 或 0x20，用位运算翻转第 5 位。
template <typename CharType>
constexpr CharType ToASCIILower(CharType c) {
  return static_cast<CharType>(c | (static_cast<CharType>(IsASCIIUpper(c)) << 5));
}

template <typename CharType>
constexpr CharType ToASCIIUpper(CharType c) {
  return static_cast<CharType>(c & ~(static_cast<CharType>(IsASCIILower(c)) << 5));
}

// LChar 的小写映射表：在热点循环里查表比比较+位运算更快（Blink 同样提供）。
// 用 C++17 inline constexpr 变量在编译期生成：只有 'A'..'Z' 映射为小写，其余字节原样。
struct ASCIICaseFoldTable {
  LChar data[256];
  constexpr ASCIICaseFoldTable() : data() {
    for (int i = 0; i < 256; ++i)
      data[i] = ToASCIILower(static_cast<LChar>(i));
  }
};
inline constexpr ASCIICaseFoldTable kASCIICaseFoldTable{};

inline LChar ToASCIILowerByTable(LChar c) {
  return kASCIICaseFoldTable.data[c];
}

template <typename CharType>
constexpr int ToASCIIHexValue(CharType c) {
  DCHECK(IsASCIIHexDigit(c));
  return c < 'A' ? c - '0' : (c - 'A' + 10) & 0xF;
}

template <typename CharType>
constexpr int ToASCIIHexValue(CharType upper, CharType lower) {
  return (ToASCIIHexValue(upper) << 4) | ToASCIIHexValue(lower);
}

constexpr char LowerNibbleToASCIIHexDigit(unsigned value) {
  unsigned nibble = value & 0xF;
  return static_cast<char>(nibble < 10 ? '0' + nibble : 'A' + nibble - 10);
}

constexpr char UpperNibbleToASCIIHexDigit(unsigned value) {
  return LowerNibbleToASCIIHexDigit(value >> 4);
}

constexpr char LowerNibbleToLowerASCIIHexDigit(unsigned value) {
  unsigned nibble = value & 0xF;
  return static_cast<char>(nibble < 10 ? '0' + nibble : 'a' + nibble - 10);
}

// 与一个已知是小写 ASCII 字母的字符做大小写不敏感比较（解析器里常见：c 是否为 'x' 或 'X'）。
template <typename CharType>
constexpr bool IsASCIIAlphaCaselessEqual(CharType c, char lower_letter) {
  DCHECK(IsASCIILower(lower_letter));
  return (c | 0x20) == lower_letter;
}

}  // namespace WTF

using WTF::IsASCII;
using WTF::IsASCIIAlpha;
using WTF::IsASCIIAlphanumeric;
using WTF::IsASCIIDigit;
using WTF::IsASCIIHexDigit;
using WTF::IsASCIILower;
using WTF::IsASCIISpace;
using WTF::IsASCIIUpper;
using WTF::ToASCIIHexValue;
using WTF::ToASCIILower;
using WTF::ToASCIIUpper;

#endif  // WTF_TEXT_ASCII_CTYPE_H_
