#include "wtf/threading.h"

#include <atomic>

namespace WTF {

namespace {
std::atomic<ThreadId> g_next_thread_id{1};
std::atomic<ThreadId> g_main_thread_id{kInvalidThreadId};
thread_local ThreadId t_current_thread_id = kInvalidThreadId;
}  // namespace

ThreadId CurrentThread() {
  if (UNLIKELY(t_current_thread_id == kInvalidThreadId)) {
    t_current_thread_id =
        g_next_thread_id.fetch_add(1, std::memory_order_relaxed);
  }
  return t_current_thread_id;
}

bool IsInitialized() {
  return g_main_thread_id.load(std::memory_order_acquire) != kInvalidThreadId;
}

bool IsMainThread() {
  DCHECK(IsInitialized());
  return CurrentThread() == g_main_thread_id.load(std::memory_order_relaxed);
}

namespace internal {
void InitializeMainThread() {
  ThreadId expected = kInvalidThreadId;
  // 只允许初始化一次；重复调用（必须来自同一线程）是无害的。
  if (!g_main_thread_id.compare_exchange_strong(expected, CurrentThread(),
                                                std::memory_order_acq_rel)) {
    CHECK_EQ(expected, CurrentThread());
  }
}
}  // namespace internal

}  // namespace WTF
