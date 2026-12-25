// 字符类型定义。
//   LChar：Latin-1 字符（8 位），绝大多数网页文本只需要它，内存减半；
//   UChar：UTF-16 码元（16 位），与 JavaScript/DOM 的字符串模型一致；
//   UChar32：Unicode 码点（可能是负数表示错误，沿用 ICU 习惯用有符号类型）。
#ifndef WTF_TEXT_WTF_UCHAR_H_
#define WTF_TEXT_WTF_UCHAR_H_

#include <cstdint>

using LChar = uint8_t;
using UChar = char16_t;
using UChar32 = int32_t;

#endif  // WTF_TEXT_WTF_UCHAR_H_
