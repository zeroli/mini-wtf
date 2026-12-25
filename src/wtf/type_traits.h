// 类型萃取工具。
//
// WTF 的容器大量依赖"编译期类型信息"来选择最快的实现路径，
// 比如可平凡拷贝的类型直接 memcpy，而不是逐个调用拷贝构造函数。
// 这里放置与具体容器无关的通用萃取；容器专用的萃取见 vector_traits.h / hash_traits.h。
#ifndef WTF_TYPE_TRAITS_H_
#define WTF_TYPE_TRAITS_H_

#include <type_traits>

namespace WTF {

// T 是否是模板 U<...> 的某个实例化的子类。
// 例如 IsSubclassOfTemplate<MyObj, RefCounted>::value。
template <typename T, template <typename...> class U>
class IsSubclassOfTemplate {
  template <typename... Args>
  static std::true_type Test(const U<Args...>*);
  static std::false_type Test(...);

 public:
  static constexpr bool value =
      decltype(Test(std::declval<std::remove_cv_t<T>*>()))::value;
};

// T 是否是 U<...> 本身的实例化。
template <typename T, template <typename...> class U>
struct IsSpecializationOf : std::false_type {};
template <template <typename...> class U, typename... Args>
struct IsSpecializationOf<U<Args...>, U> : std::true_type {};

// T 是否在类型列表 Ts 中。
template <typename T, typename... Ts>
inline constexpr bool IsAnyOf = (std::is_same_v<T, Ts> || ...);

// 用于在 static_assert 中延迟求值（依赖模板参数才报错）。
template <typename T>
inline constexpr bool kAlwaysFalse = false;

}  // namespace WTF

#endif  // WTF_TYPE_TRAITS_H_
