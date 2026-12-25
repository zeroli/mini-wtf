// 标准库补充工具。
#ifndef WTF_STD_LIB_EXTRAS_H_
#define WTF_STD_LIB_EXTRAS_H_

#include <new>
#include <type_traits>
#include <utility>

#include "wtf/build_config.h"

// DEFINE_STATIC_LOCAL(Type, name, (args))：
// 定义一个"永不析构"的函数内静态对象。
//
// 为什么不用普通的 static 对象？
//   1. 进程退出时析构静态对象既浪费时间，又可能访问已被销毁的其他全局对象
//      （静态析构顺序问题）。浏览器直接让 OS 回收内存即可。
//   2. Chromium 禁止带非平凡析构函数的全局/静态对象（-Wexit-time-destructors）。
// 做法：在 static 的对齐字节数组上 placement new，然后永不调用析构函数。
#define DEFINE_STATIC_LOCAL(Type, Name, Arguments)          \
  static ::WTF::StaticSingleton<Type> Name##_storage =      \
      ::WTF::StaticSingleton<Type> Arguments;               \
  Type& Name = *Name##_storage.Get()

namespace WTF {

// 不析构的单例存储（类似 base::NoDestructor）。
template <typename T>
class StaticSingleton {
 public:
  template <typename... Args>
  explicit StaticSingleton(Args&&... args) {
    new (storage_) T(std::forward<Args>(args)...);
  }
  StaticSingleton(const StaticSingleton&) = delete;
  StaticSingleton& operator=(const StaticSingleton&) = delete;
  // 故意不定义析构函数逻辑：对象永远不会被析构。
  ~StaticSingleton() = default;

  T* Get() { return std::launder(reinterpret_cast<T*>(storage_)); }

 private:
  alignas(T) unsigned char storage_[sizeof(T)];
};

// 安全的向下转型：Debug 下可在此加入类型检查，Release 下零开销。
template <typename To, typename From>
ALWAYS_INLINE To* UnsafeTo(From* from) {
  static_assert(std::is_base_of_v<From, To>, "only downcast is allowed");
  return static_cast<To*>(from);
}

}  // namespace WTF

#endif  // WTF_STD_LIB_EXTRAS_H_
