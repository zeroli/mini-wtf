// 线程同步原语：Lock（互斥锁）与 SpinLock（自旋锁）。
//
// Blink 早期有自己的 WTF::Mutex，现在统一使用 base::Lock；PartitionAlloc 内部
// 使用自旋锁 + futex 的混合锁。这里给出两个教学版本：
//   - Lock：包装 std::mutex，DCHECK 构建下额外记录持有者线程，支持 AssertAcquired()。
//   - SpinLock：基于 std::atomic 的 TTAS（test-and-test-and-set）自旋锁，
//     适合临界区极短（几十条指令）的场景，比如分配器的空闲链表操作。
#ifndef WTF_THREADING_PRIMITIVES_H_
#define WTF_THREADING_PRIMITIVES_H_

#include <atomic>
#include <mutex>
#include <thread>

#include "wtf/assertions.h"
#include "wtf/threading.h"

namespace WTF {

class Lock {
 public:
  Lock() = default;
  Lock(const Lock&) = delete;
  Lock& operator=(const Lock&) = delete;

  void Acquire() {
    mutex_.lock();
#if WTF_DCHECK_IS_ON
    owner_.store(CurrentThread(), std::memory_order_relaxed);
#endif
  }
  void Release() {
#if WTF_DCHECK_IS_ON
    DCHECK_EQ(owner_.load(std::memory_order_relaxed), CurrentThread());
    owner_.store(0, std::memory_order_relaxed);
#endif
    mutex_.unlock();
  }
  bool Try() {
    if (!mutex_.try_lock())
      return false;
#if WTF_DCHECK_IS_ON
    owner_.store(CurrentThread(), std::memory_order_relaxed);
#endif
    return true;
  }
  // 断言当前线程持有该锁（仅 DCHECK 构建生效）。
  void AssertAcquired() const {
#if WTF_DCHECK_IS_ON
    DCHECK_EQ(owner_.load(std::memory_order_relaxed), CurrentThread());
#endif
  }

 private:
  std::mutex mutex_;
#if WTF_DCHECK_IS_ON
  std::atomic<ThreadId> owner_{0};
#endif
};

// 自旋锁。
class SpinLock {
 public:
  SpinLock() = default;
  SpinLock(const SpinLock&) = delete;
  SpinLock& operator=(const SpinLock&) = delete;

  ALWAYS_INLINE void Acquire() {
    // 快路径：无竞争时一次原子交换即可拿到锁。
    if (LIKELY(!locked_.exchange(true, std::memory_order_acquire)))
      return;
    AcquireSlow();
  }
  ALWAYS_INLINE void Release() {
    locked_.store(false, std::memory_order_release);
  }
  bool Try() { return !locked_.exchange(true, std::memory_order_acquire); }

 private:
  NOINLINE void AcquireSlow() {
    int spins = 0;
    for (;;) {
      // TTAS：先用只读的 load 自旋，等看到锁空闲再尝试 exchange。
      // 只读自旋时缓存行处于 Shared 状态，不会在核心间来回失效（cache ping-pong）。
      while (locked_.load(std::memory_order_relaxed)) {
        if (++spins < 64) {
          CpuRelax();
        } else {
          std::this_thread::yield();  // 自旋太久就让出 CPU
          spins = 0;
        }
      }
      if (!locked_.exchange(true, std::memory_order_acquire))
        return;
    }
  }
  static ALWAYS_INLINE void CpuRelax() {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();  // PAUSE 指令：降低功耗、避免内存序误判带来的流水线清空
#endif
  }

  std::atomic<bool> locked_{false};
};

// RAII 加锁器，模板化以同时支持 Lock 与 SpinLock。
template <typename LockType>
class AutoLockT {
 public:
  explicit AutoLockT(LockType& lock) : lock_(lock) { lock_.Acquire(); }
  ~AutoLockT() { lock_.Release(); }
  AutoLockT(const AutoLockT&) = delete;
  AutoLockT& operator=(const AutoLockT&) = delete;

 private:
  LockType& lock_;
};

using AutoLock = AutoLockT<Lock>;
using SpinLockGuard = AutoLockT<SpinLock>;

}  // namespace WTF

#endif  // WTF_THREADING_PRIMITIVES_H_
