#include <atomic>
#include <thread>
#include <vector>

#include "mini_test.h"
#include "wtf/std_lib_extras.h"
#include "wtf/thread_specific.h"
#include "wtf/threading.h"
#include "wtf/threading_primitives.h"

TEST(Threading, MainThreadAndIds) {
  EXPECT_TRUE(WTF::IsInitialized());
  EXPECT_TRUE(IsMainThread());
  WTF::ThreadId main_id = WTF::CurrentThread();
  EXPECT_NE(main_id, WTF::kInvalidThreadId);
  EXPECT_EQ(WTF::CurrentThread(), main_id);

  bool other_is_main = true;
  WTF::ThreadId other_id = 0;
  std::thread t([&] {
    other_is_main = IsMainThread();
    other_id = WTF::CurrentThread();
  });
  t.join();
  EXPECT_FALSE(other_is_main);
  EXPECT_NE(other_id, main_id);
}

TEST(Threading, ThreadChecker) {
  WTF::ThreadChecker checker;
  EXPECT_TRUE(checker.CalledOnValidThread());
  bool valid_on_other = true;
  std::thread([&] { valid_on_other = checker.CalledOnValidThread(); }).join();
  EXPECT_FALSE(valid_on_other);

  // 解绑后交给另一个线程使用
  checker.DetachFromThread();
  bool rebound = false;
  std::thread([&] { rebound = checker.BindOrCheck(); }).join();
  EXPECT_TRUE(rebound);
  EXPECT_FALSE(checker.CalledOnValidThread());
}

template <typename LockType>
static void HammerLock() {
  LockType lock;
  int64_t counter = 0;  // 非原子，靠锁保护
  constexpr int kThreads = 4;
  constexpr int kIters = 20000;
  std::vector<std::thread> threads;
  for (int i = 0; i < kThreads; ++i) {
    threads.emplace_back([&] {
      for (int j = 0; j < kIters; ++j) {
        WTF::AutoLockT<LockType> guard(lock);
        ++counter;
      }
    });
  }
  for (auto& t : threads)
    t.join();
  EXPECT_EQ(counter, int64_t{kThreads} * kIters);
}

TEST(ThreadingPrimitives, LockMutualExclusion) {
  HammerLock<WTF::Lock>();
}

TEST(ThreadingPrimitives, SpinLockMutualExclusion) {
  HammerLock<WTF::SpinLock>();
}

TEST(ThreadingPrimitives, TryAndAssertAcquired) {
  WTF::Lock lock;
  EXPECT_TRUE(lock.Try());
  lock.AssertAcquired();
  bool other_got = true;
  std::thread([&] { other_got = lock.Try(); }).join();
  EXPECT_FALSE(other_got);
  lock.Release();

  WTF::SpinLock spin;
  EXPECT_TRUE(spin.Try());
  EXPECT_FALSE(spin.Try());
  spin.Release();
}

namespace {
std::atomic<int> g_live_objects{0};
struct PerThreadData {
  PerThreadData() { ++g_live_objects; }
  ~PerThreadData() { --g_live_objects; }
  int value = 0;
};
}  // namespace

TEST(ThreadSpecific, PerThreadInstancesAndCleanup) {
  DEFINE_STATIC_LOCAL(ThreadSpecific<PerThreadData>, data, ());
  int live_before = g_live_objects.load();

  data->value = 1;
  EXPECT_TRUE(data.IsSet());
  EXPECT_EQ(g_live_objects.load(), live_before + 1);

  int seen_in_thread = -1;
  bool set_before_access = true;
  std::thread t([&] {
    set_before_access = data.IsSet();
    seen_in_thread = data->value;  // 新线程拿到全新的默认构造实例
    data->value = 99;
  });
  t.join();
  EXPECT_FALSE(set_before_access);
  EXPECT_EQ(seen_in_thread, 0);
  EXPECT_EQ(data->value, 1);  // 主线程实例不受影响
  // 子线程退出时其实例已被销毁
  EXPECT_EQ(g_live_objects.load(), live_before + 1);
}

TEST(ThreadSpecific, IndependentKeys) {
  ThreadSpecific<int> a;
  ThreadSpecific<int> b;
  *a = 5;
  *b = 7;
  EXPECT_EQ(*a, 5);
  EXPECT_EQ(*b, 7);
}
