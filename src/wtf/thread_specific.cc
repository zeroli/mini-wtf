#include "wtf/thread_specific.h"

#include <atomic>
#include <vector>

#if !defined(_MSC_VER)
#include <pthread.h>
#endif

namespace WTF {
namespace internal {

namespace {

std::atomic<size_t> g_next_key{0};

struct Slot {
  void* value = nullptr;
  ThreadSpecificDestructor destructor = nullptr;
};

// 每个线程一个槽数组；线程退出时负责清理。
class ThreadSlots {
 public:
  ~ThreadSlots() {
    // 析构函数中可能再次访问其他 ThreadSpecific（例如 T 的析构用到了
    // 另一个每线程对象），因此逐个取出后置空，并按逆序销毁。
    for (size_t i = slots_.size(); i-- > 0;) {
      Slot slot = slots_[i];
      slots_[i] = Slot();
      if (slot.value && slot.destructor)
        slot.destructor(slot.value);
    }
  }
  Slot* Find(size_t key) { return key < slots_.size() ? &slots_[key] : nullptr; }
  Slot& Ensure(size_t key) {
    if (key >= slots_.size())
      slots_.resize(key + 1);
    return slots_[key];
  }

 private:
  std::vector<Slot> slots_;
};

#if defined(_MSC_VER)

// MSVC 的 thread_local 析构顺序可靠，直接使用。
thread_local ThreadSlots t_slots;
ThreadSlots* CurrentSlots() {
  return &t_slots;
}

#else

// MinGW 的 thread_local 基于 emutls：线程退出时，emutls 可能先释放变量的存储，
// 然后才运行其析构函数（析构函数读到已释放的内存，Debug 堆下表现为 0xfeeefeee）。
// 因此非 MSVC 平台完全不用 thread_local，而是使用 pthread key 及其析构函数，
// 这也是 Blink 在 POSIX 上的做法（pthread_key_create）。
pthread_key_t SlotsKey() {
  static const pthread_key_t key = [] {
    pthread_key_t k;
    // 线程退出时 pthread 已把该 key 的值置空，再调用析构函数。若析构期间又访问了
    // ThreadSpecific，会创建新的 ThreadSlots，pthread 会再调用一轮析构。
    pthread_key_create(&k, [](void* p) { delete static_cast<ThreadSlots*>(p); });
    return k;
  }();
  return key;
}

ThreadSlots* CurrentSlots() {
  auto* slots = static_cast<ThreadSlots*>(pthread_getspecific(SlotsKey()));
  if (!slots) {
    slots = new ThreadSlots();
    pthread_setspecific(SlotsKey(), slots);
  }
  return slots;
}

#endif

}  // namespace

size_t AllocateThreadSpecificKey() {
  return g_next_key.fetch_add(1, std::memory_order_relaxed);
}

void* GetThreadSpecific(size_t key) {
  Slot* slot = CurrentSlots()->Find(key);
  return slot ? slot->value : nullptr;
}

void SetThreadSpecific(size_t key, void* value,
                       ThreadSpecificDestructor destructor) {
  Slot& slot = CurrentSlots()->Ensure(key);
  slot.value = value;
  slot.destructor = destructor;
}

}  // namespace internal
}  // namespace WTF
