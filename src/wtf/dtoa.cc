#include "wtf/dtoa.h"

#include <charconv>
#include <cmath>
#include <cstring>

#include "wtf/assertions.h"

namespace WTF {

size_t NumberToString(double value, NumberToStringBuffer& buffer) {
  auto copy = [&](const char* literal) {
    size_t length = std::strlen(literal);
    std::memcpy(buffer, literal, length + 1);
    return length;
  };
  if (std::isnan(value))
    return copy("NaN");
  if (std::isinf(value))
    return copy(value > 0 ? "Infinity" : "-Infinity");
  if (value == 0)
    return copy("0");  // 包括 -0，与 JS 一致
  // 最长的情况形如 "-1.2345678901234567e-308"（24 字符），缓冲区足够。
  auto result = std::to_chars(buffer, buffer + kNumberToStringBufferLength - 1, value);
  CHECK(result.ec == std::errc());
  *result.ptr = '\0';
  return static_cast<size_t>(result.ptr - buffer);
}

}  // namespace WTF
