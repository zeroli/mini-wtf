// 数学与位运算工具。
//
// 容器扩容、分配器分桶、哈希表容量计算都离不开这些函数。它们都是 constexpr，
// 并尽量映射到单条 CPU 指令（如 __builtin_clzll -> LZCNT/BSR）。
#ifndef WTF_MATH_EXTRAS_H_
#define WTF_MATH_EXTRAS_H_

#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

#include "wtf/assertions.h"

namespace WTF {

// x 是否为 2 的幂（0 不是）。
template <typename T>
constexpr bool IsPowerOfTwo(T x) {
  static_assert(std::is_unsigned_v<T>, "requires unsigned");
  return x && !(x & (x - 1));
}

// 前导零个数；x == 0 时返回位宽。
template <typename T>
constexpr int CountLeadingZeroBits(T x) {
  static_assert(std::is_unsigned_v<T>, "requires unsigned");
  constexpr int kBits = std::numeric_limits<T>::digits;
  if (x == 0)
    return kBits;
  if constexpr (kBits <= 32)
    return __builtin_clz(static_cast<uint32_t>(x)) - (32 - kBits);
  else
    return __builtin_clzll(static_cast<uint64_t>(x));
}

// 末尾零个数；x == 0 时返回位宽。
template <typename T>
constexpr int CountTrailingZeroBits(T x) {
  static_assert(std::is_unsigned_v<T>, "requires unsigned");
  if (x == 0)
    return std::numeric_limits<T>::digits;
  return __builtin_ctzll(static_cast<uint64_t>(x));
}

template <typename T>
constexpr int CountSetBits(T x) {
  static_assert(std::is_unsigned_v<T>, "requires unsigned");
  return __builtin_popcountll(static_cast<uint64_t>(x));
}

// floor(log2(x))，要求 x > 0。
template <typename T>
constexpr int Log2Floor(T x) {
  return std::numeric_limits<T>::digits - 1 - CountLeadingZeroBits(x);
}

// 向上取整到 2 的幂；0 和 1 都返回 1。
template <typename T>
constexpr T RoundUpToPowerOfTwo(T x) {
  static_assert(std::is_unsigned_v<T>, "requires unsigned");
  if (x <= 1)
    return 1;
  return T(1) << (std::numeric_limits<T>::digits - CountLeadingZeroBits(T(x - 1)));
}

// 按 alignment（2 的幂）对齐。
constexpr size_t AlignUp(size_t size, size_t alignment) {
  return (size + alignment - 1) & ~(alignment - 1);
}
constexpr size_t AlignDown(size_t size, size_t alignment) {
  return size & ~(alignment - 1);
}

namespace internal {
// 有符号/无符号混合比较时，直接用 < 会发生隐式转换（-1 < 1u 为 false）。
// 这里按符号分情况比较，等价于 C++20 的 std::cmp_less。
template <typename A, typename B>
constexpr bool SafeLess(A a, B b) {
  if constexpr (std::is_floating_point_v<A> || std::is_floating_point_v<B>) {
    return static_cast<long double>(a) < static_cast<long double>(b);
  } else if constexpr (std::is_signed_v<A> == std::is_signed_v<B>) {
    return a < b;
  } else if constexpr (std::is_signed_v<A>) {
    return a < 0 || static_cast<std::make_unsigned_t<A>>(a) < b;
  } else {
    return b >= 0 && a < static_cast<std::make_unsigned_t<B>>(b);
  }
}
}  // namespace internal

// 把 value 饱和转换到 [min, max]（默认为 To 的表示范围）。NaN 转为 To()。
// Blink 中大量用于把 double 布局值安全地转成 int。
template <typename To, typename From>
constexpr To ClampTo(From value,
                     To min = std::numeric_limits<To>::lowest(),
                     To max = std::numeric_limits<To>::max()) {
  if constexpr (std::is_floating_point_v<From>) {
    if (value != value)  // NaN
      return To();
  }
  if (internal::SafeLess(value, min))
    return min;
  if (internal::SafeLess(max, value))
    return max;
  return static_cast<To>(value);
}

}  // namespace WTF

using WTF::ClampTo;

#endif  // WTF_MATH_EXTRAS_H_
