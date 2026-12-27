// double -> 字符串（对应 Blink wtf/dtoa.h 中的 NumberToString）。
//
// 输出 ECMAScript 风格中"最短且可精确往返"的数字部分：NaN、Infinity、-Infinity；
// -0 输出为 "0"。数字本身由 C++17 std::to_chars 生成（libstdc++ 使用 Ryu 算法）。
#ifndef WTF_DTOA_H_
#define WTF_DTOA_H_

#include <cstddef>

namespace WTF {

constexpr size_t kNumberToStringBufferLength = 32;
using NumberToStringBuffer = char[kNumberToStringBufferLength];

// 写入 buffer（以 NUL 结尾），返回写入的字符数（不含 NUL）。
size_t NumberToString(double value, NumberToStringBuffer& buffer);

}  // namespace WTF

#endif  // WTF_DTOA_H_
