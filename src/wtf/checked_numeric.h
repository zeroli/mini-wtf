// CheckedNumeric：带溢出检测的整数运算。
//
// 对应 Chromium 的 base/numerics/checked_math.h（简化版）。
// 容器在计算 "元素个数 * sizeof(T)" 时若发生整数溢出，会分配出一块过小的内存，
// 随后写入就会越界——这是浏览器历史上非常常见的漏洞类型。
// CheckedNumeric 把"是否溢出"作为状态一路携带，最后统一检查：
//
//   CheckedNumeric<size_t> bytes = count;
//   bytes *= sizeof(T);
//   bytes += header;
//   size_t n = bytes.ValueOrDie();   // 任何一步溢出都会在这里 CHECK 失败
#ifndef WTF_CHECKED_NUMERIC_H_
#define WTF_CHECKED_NUMERIC_H_

#include <limits>
#include <type_traits>

#include "wtf/assertions.h"

namespace WTF {

template <typename T>
class CheckedNumeric {
  static_assert(std::is_integral_v<T>, "CheckedNumeric requires integral T");

 public:
  constexpr CheckedNumeric() = default;
  constexpr CheckedNumeric(T value) : value_(value) {}  // NOLINT 允许隐式转换

  // 从其他整数类型构造：超出 T 的范围则标记为无效。
  template <typename U, typename = std::enable_if_t<std::is_integral_v<U> &&
                                                    !std::is_same_v<U, T>>>
  constexpr CheckedNumeric(U value) {  // NOLINT
    valid_ = !__builtin_add_overflow(value, 0, &value_);
  }

  constexpr bool IsValid() const { return valid_; }

  // 溢出时崩溃。
  constexpr T ValueOrDie() const {
    CHECK(valid_);
    return value_;
  }
  constexpr T ValueOrDefault(T default_value) const {
    return valid_ ? value_ : default_value;
  }
  // 把结果写入 *out，返回是否有效。
  template <typename U>
  constexpr bool AssignIfValid(U* out) const {
    if (!valid_)
      return false;
    U tmp{};
    if (__builtin_add_overflow(value_, 0, &tmp))
      return false;
    *out = tmp;
    return true;
  }

  constexpr CheckedNumeric& operator+=(CheckedNumeric rhs) {
    valid_ = valid_ && rhs.valid_ &&
             !__builtin_add_overflow(value_, rhs.value_, &value_);
    return *this;
  }
  constexpr CheckedNumeric& operator-=(CheckedNumeric rhs) {
    valid_ = valid_ && rhs.valid_ &&
             !__builtin_sub_overflow(value_, rhs.value_, &value_);
    return *this;
  }
  constexpr CheckedNumeric& operator*=(CheckedNumeric rhs) {
    valid_ = valid_ && rhs.valid_ &&
             !__builtin_mul_overflow(value_, rhs.value_, &value_);
    return *this;
  }
  constexpr CheckedNumeric& operator/=(CheckedNumeric rhs) {
    // 除零、以及 INT_MIN / -1 都视为无效。
    if (!valid_ || !rhs.valid_ || rhs.value_ == 0 ||
        (std::is_signed_v<T> && value_ == std::numeric_limits<T>::min() &&
         rhs.value_ == T(-1))) {
      valid_ = false;
      return *this;
    }
    value_ /= rhs.value_;
    return *this;
  }

  friend constexpr CheckedNumeric operator+(CheckedNumeric a, CheckedNumeric b) {
    return a += b;
  }
  friend constexpr CheckedNumeric operator-(CheckedNumeric a, CheckedNumeric b) {
    return a -= b;
  }
  friend constexpr CheckedNumeric operator*(CheckedNumeric a, CheckedNumeric b) {
    return a *= b;
  }
  friend constexpr CheckedNumeric operator/(CheckedNumeric a, CheckedNumeric b) {
    return a /= b;
  }

 private:
  T value_ = 0;
  bool valid_ = true;
};

// 便捷函数：CheckAdd(a, b).ValueOrDie()
template <typename T>
constexpr CheckedNumeric<T> CheckAdd(T a, T b) {
  return CheckedNumeric<T>(a) + b;
}
template <typename T>
constexpr CheckedNumeric<T> CheckMul(T a, T b) {
  return CheckedNumeric<T>(a) * b;
}

}  // namespace WTF

using WTF::CheckedNumeric;

#endif  // WTF_CHECKED_NUMERIC_H_
