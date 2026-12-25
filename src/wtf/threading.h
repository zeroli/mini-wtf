// 线程身份：当前线程 ID、主线程判断、ThreadChecker。
//
// Blink 的大多数对象（DOM、String、AtomicString……）都是"线程亲和"的：
// 只能在创建它的线程上使用。WTF 不给它们加锁（加锁太贵），而是用 DCHECK
// 在开发期检查"是否在正确的线程上被访问"。这正是 ThreadChecker 的用途。
#ifndef WTF_THREADING_H_
#define WTF_THREADING_H_

#include <cstdint>

#include "wtf/assertions.h"

namespace WTF {

// 进程内唯一的小整数线程 ID，从 1 开始递增（0 表示"无线程"）。
using ThreadId = uint32_t;
constexpr ThreadId kInvalidThreadId = 0;

// 当前线程的 ID。首次调用时分配，之后从 thread_local 中读取，开销极低。
ThreadId CurrentThread();

// 是否为主线程。主线程由 WTF::Initialize() 记录。
bool IsMainThread();
// 是否已调用过 WTF::Initialize()。
bool IsInitialized();

namespace internal {
// 由 WTF::Initialize() 调用。
void InitializeMainThread();
}  // namespace internal

// 线程亲和检查器：记录首次使用它的线程，之后检查调用线程是否一致。
// 用法：
//   class Foo { ThreadChecker checker_; void Bar() { DCHECK(checker_.CalledOnValidThread()); } };
class ThreadChecker {
 public:
  ThreadChecker() : bound_thread_(CurrentThread()) {}

  bool CalledOnValidThread() const { return bound_thread_ == CurrentThread(); }
  // 解除绑定，下一次调用 CalledOnValidThread() 的线程成为新的绑定线程。
  // 用于"在 A 线程创建，交给 B 线程独占使用"的场景。
  void DetachFromThread() { bound_thread_ = kInvalidThreadId; }
  // 在 DetachFromThread 之后重新绑定到当前线程。
  bool BindOrCheck() {
    if (bound_thread_ == kInvalidThreadId)
      bound_thread_ = CurrentThread();
    return CalledOnValidThread();
  }

 private:
  ThreadId bound_thread_;
};

}  // namespace WTF

using WTF::IsMainThread;

#endif  // WTF_THREADING_H_
