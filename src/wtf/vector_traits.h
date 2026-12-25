// VectorTraits：告诉容器"这个类型可以用哪些更快的方式处理"。
//
// 关键概念 —— 可重定位（relocatable / memcpy-movable）：
//   很多类型虽然有非平凡的拷贝/移动构造与析构（如 scoped_refptr、String），
//   但"把它的字节原样搬到另一个地址，然后忘掉旧地址"是完全正确的：
//   它们没有指向自身的指针。对这类类型，扩容时可以一次 memcpy 搬走所有元素，
//   而不是逐个 移动构造 + 析构。C++ 标准直到 C++26 才引入 trivially relocatable，
//   而 WTF 早就通过 traits 手动声明了。
//
// 各字段含义：
//   kNeedsDestruction        析构时需要逐个调用析构函数
//   kCanInitializeWithMemset 默认构造等价于全 0 字节
//   kCanMoveWithMemcpy       可重定位（见上）
//   kCanCopyWithMemcpy       拷贝构造等价于 memcpy
//   kCanFillWithMemset       用同一个值填充时可用 memset（仅 1 字节类型）
//   kCanCompareWithMemcmp    相等比较等价于 memcmp
#ifndef WTF_VECTOR_TRAITS_H_
#define WTF_VECTOR_TRAITS_H_

#include <memory>
#include <type_traits>
#include <utility>

template <typename T>
class scoped_refptr;

namespace WTF {

template <typename T>
struct VectorTraitsBase {
  static constexpr bool kNeedsDestruction = !std::is_trivially_destructible_v<T>;
  static constexpr bool kCanInitializeWithMemset =
      std::is_trivially_default_constructible_v<T>;
  static constexpr bool kCanMoveWithMemcpy = std::is_trivially_move_constructible_v<T> &&
                                             std::is_trivially_destructible_v<T>;
  static constexpr bool kCanCopyWithMemcpy = std::is_trivially_copy_constructible_v<T>;
  static constexpr bool kCanFillWithMemset =
      std::is_arithmetic_v<T> && sizeof(T) == 1;
  // 浮点数不能 memcmp（+0.0 == -0.0，NaN != NaN），结构体可能有填充字节。
  static constexpr bool kCanCompareWithMemcmp =
      std::is_integral_v<T> || std::is_enum_v<T> || std::is_pointer_v<T>;
};

template <typename T>
struct VectorTraits : VectorTraitsBase<T> {};

// "简单类"：可重定位、可用 0 初始化，但需要析构、不能 memcpy 拷贝。
// 智能指针、String、AtomicString 都属于这一类。
template <typename T>
struct SimpleClassVectorTraits : VectorTraitsBase<T> {
  static constexpr bool kCanInitializeWithMemset = true;
  static constexpr bool kCanMoveWithMemcpy = true;
  static constexpr bool kCanCompareWithMemcmp = true;  // 比较的就是内部指针
};

template <typename P>
struct VectorTraits<scoped_refptr<P>> : SimpleClassVectorTraits<scoped_refptr<P>> {};

template <typename P>
struct VectorTraits<std::unique_ptr<P>>
    : SimpleClassVectorTraits<std::unique_ptr<P>> {};

// pair 的各项能力 = 两个成员能力的"与"。
template <typename First, typename Second>
struct VectorTraits<std::pair<First, Second>> {
  using A = VectorTraits<First>;
  using B = VectorTraits<Second>;
  static constexpr bool kNeedsDestruction = A::kNeedsDestruction || B::kNeedsDestruction;
  static constexpr bool kCanInitializeWithMemset =
      A::kCanInitializeWithMemset && B::kCanInitializeWithMemset;
  static constexpr bool kCanMoveWithMemcpy = A::kCanMoveWithMemcpy && B::kCanMoveWithMemcpy;
  static constexpr bool kCanCopyWithMemcpy = A::kCanCopyWithMemcpy && B::kCanCopyWithMemcpy;
  static constexpr bool kCanFillWithMemset = false;
  static constexpr bool kCanCompareWithMemcmp = false;
};

}  // namespace WTF

using WTF::SimpleClassVectorTraits;
using WTF::VectorTraits;

#endif  // WTF_VECTOR_TRAITS_H_
