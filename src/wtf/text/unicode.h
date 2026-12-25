// Unicode 基础常量与 UTF-16 代理对工具（Blink 中这些来自 ICU 的 U16_* 宏与
// wtf/text/character_names.h；mini-wtf 不依赖 ICU，用 constexpr 函数自行实现）。
//
// UTF-16 回顾：
//   BMP 码点 U+0000..U+FFFF（除代理区）直接用一个 16 位单元表示；
//   补充平面 U+10000..U+10FFFF 先减 0x10000 得到 20 位，拆成高 10 位 + 低 10 位：
//     lead  = 0xD800 + 高 10 位   （0xD800..0xDBFF）
//     trail = 0xDC00 + 低 10 位   （0xDC00..0xDFFF）
//   单独出现的 lead/trail 称为"孤立代理"，是非法 UTF-16，但 JavaScript 字符串允许它存在，
//   所以 WTF::String 也必须能容纳。
#ifndef WTF_TEXT_UNICODE_H_
#define WTF_TEXT_UNICODE_H_

#include "wtf/text/wtf_uchar.h"

namespace WTF {
namespace unicode {

constexpr UChar32 kMaxCodePoint = 0x10FFFF;
constexpr UChar kReplacementCharacter = 0xFFFD;  // 解码错误时的替代字符 �
constexpr UChar kByteOrderMark = 0xFEFF;
constexpr UChar kNoBreakSpace = 0x00A0;
constexpr UChar kZeroWidthSpace = 0x200B;

constexpr bool IsLeadSurrogate(UChar32 c) {
  return (c & 0xFFFFFC00) == 0xD800;
}
constexpr bool IsTrailSurrogate(UChar32 c) {
  return (c & 0xFFFFFC00) == 0xDC00;
}
constexpr bool IsSurrogate(UChar32 c) {
  return (c & 0xFFFFF800) == 0xD800;
}
// 代理区之外、且不超过 U+10FFFF 的码点才是合法的 Unicode 标量值。
constexpr bool IsScalarValue(UChar32 c) {
  return c >= 0 && c <= kMaxCodePoint && !IsSurrogate(c);
}
constexpr bool IsBMP(UChar32 c) {
  return static_cast<uint32_t>(c) <= 0xFFFF;
}

// 合并代理对：((lead - 0xD800) << 10) + (trail - 0xDC00) + 0x10000，化简为一个常量偏移。
constexpr UChar32 ToSupplementary(UChar lead, UChar trail) {
  return (static_cast<UChar32>(lead) << 10) + static_cast<UChar32>(trail) -
         ((0xD800 << 10) + 0xDC00 - 0x10000);
}
constexpr UChar LeadSurrogate(UChar32 c) {
  return static_cast<UChar>((c >> 10) + (0xD800 - (0x10000 >> 10)));
}
constexpr UChar TrailSurrogate(UChar32 c) {
  return static_cast<UChar>((c & 0x3FF) | 0xDC00);
}
// 码点需要的 UTF-16 单元数（1 或 2）。
constexpr int UTF16Length(UChar32 c) {
  return IsBMP(c) ? 1 : 2;
}
// 码点需要的 UTF-8 字节数（1..4）。
constexpr int UTF8Length(UChar32 c) {
  return c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
}

}  // namespace unicode
}  // namespace WTF

#endif  // WTF_TEXT_UNICODE_H_
