// IntegerToStringConverter：在栈上把整数格式化为十进制字符（对应 Blink wtf/text/integer_to_string_conversion.h）。
//
// String::Number 和 StringBuilder::AppendNumber 共用它：
// 先在栈缓冲区里从后往前写数字，再一次性拷贝到目标，不产生临时 String。
#ifndef WTF_TEXT_INTEGER_TO_STRING_CONVERSION_H_
#define WTF_TEXT_INTEGER_TO_STRING_CONVERSION_H_

#include <limits>
#include <type_traits>

#include "wtf/text/string_view.h"
#include "wtf/wtf_size_t.h"

namespace WTF {

template <typename IntegerType>
class IntegerToStringConverter {
  static_assert(std::is_integral_v<IntegerType>, "");

 public:
  // digits10 + 1 位数字，再加一位负号。
  static constexpr int kBufferSize = std::numeric_limits<IntegerType>::digits10 + 2;

  explicit IntegerToStringConverter(IntegerType value) {
    using U = std::make_unsigned_t<IntegerType>;
    bool negative = value < 0;
    // 先转无符号再取负：对 INT_MIN 直接取负是未定义行为。
    U magnitude = negative ? static_cast<U>(0) - static_cast<U>(value) : static_cast<U>(value);
    LChar* end = buffer_ + kBufferSize;
    begin_ = end;
    do {
      *--begin_ = static_cast<LChar>('0' + magnitude % 10);
      magnitude /= 10;
    } while (magnitude);
    if (negative)
      *--begin_ = '-';
  }

  const LChar* Characters8() const { return begin_; }
  wtf_size_t length() const { return static_cast<wtf_size_t>(buffer_ + kBufferSize - begin_); }
  StringView View() const { return StringView(begin_, length()); }

 private:
  LChar buffer_[kBufferSize];
  LChar* begin_;
};

}  // namespace WTF

#endif  // WTF_TEXT_INTEGER_TO_STRING_CONVERSION_H_
