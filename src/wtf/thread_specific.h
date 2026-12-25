// ThreadSpecific<T>：每个线程一份的 T 实例（惰性创建，线程退出时销毁）。
//
// 为什么不直接用 C++11 的 thread_local？
//   - thread_local 只能用于静态存储期变量，类型在编译期固定；而 Blink 需要
//     "某个对象拥有一个每线程成员"，例如每个线程各自的 AtomicStringTable。
//   - 需要惰性构造（大多数线程永远不会用到某些每线程数据）。
//
// 实现（教学版，模拟 pthread_key_create 的原理）：
//   1. 每个 ThreadSpecific 实例在构造时分配一个全局唯一的 key（槽号）。
//   2. 每个线程拥有一个槽数组 slots[key] -> T*（通过 pthread key 或 MSVC thread_local 定位）。
//   3. 线程退出时，槽数组被销毁，逆序销毁所有 T。
//
// Blink 真实实现还对主线程做了特殊优化：主线程的值直接存在 ThreadSpecific
// 对象内部（main_thread_storage_），访问时省去 TLS 查找。
#ifndef WTF_THREAD_SPECIFIC_H_
#define WTF_THREAD_SPECIFIC_H_

#include <cstddef>

#include "wtf/build_config.h"

namespace WTF {

namespace internal {
using ThreadSpecificDestructor = void (*)(void*);

// 分配一个新的槽号。
size_t AllocateThreadSpecificKey();
// 取当前线程 key 槽中的值（未设置时为 nullptr）。
void* GetThreadSpecific(size_t key);
// 设置当前线程 key 槽中的值，线程退出时调用 destructor(value)。
void SetThreadSpecific(size_t key, void* value,
                       ThreadSpecificDestructor destructor);
}  // namespace internal

template <typename T>
class ThreadSpecific {
 public:
  ThreadSpecific() : key_(internal::AllocateThreadSpecificKey()) {}
  ThreadSpecific(const ThreadSpecific&) = delete;
  ThreadSpecific& operator=(const ThreadSpecific&) = delete;
  // 通常配合 DEFINE_STATIC_LOCAL 使用，永不析构；槽号不回收。
  ~ThreadSpecific() = default;

  // 返回当前线程的实例，首次访问时默认构造。
  T* Get() {
    void* value = internal::GetThreadSpecific(key_);
    if (LIKELY(value))
      return static_cast<T*>(value);
    return CreateForCurrentThread();
  }
  // 当前线程是否已创建实例（不触发创建）。
  bool IsSet() const { return internal::GetThreadSpecific(key_) != nullptr; }

  T* operator->() { return Get(); }
  T& operator*() { return *Get(); }
  operator T*() { return Get(); }  // NOLINT

 private:
  NOINLINE T* CreateForCurrentThread() {
    T* value = new T();
    internal::SetThreadSpecific(key_, value, [](void* p) {
      delete static_cast<T*>(p);
    });
    return value;
  }

  const size_t key_;
};

}  // namespace WTF

using WTF::ThreadSpecific;

#endif  // WTF_THREAD_SPECIFIC_H_
