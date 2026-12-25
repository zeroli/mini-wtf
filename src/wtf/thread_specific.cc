#include "wtf/thread_specific.h"

#include <atomic>
#include <vector>

namespace WTF {
namespace internal {

namespace {

std::atomic<size_t> g_next_key{0};

struct Slot {
  void* value = nullptr;
  ThreadSpecificDestructor destructor = nullptr;
};

// 每个线程一个槽数组；线程退出时其析构函数负责清理。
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

thread_local ThreadSlots t_slots;

}  // namespace

size_t AllocateThreadSpecificKey() {
  return g_next_key.fetch_add(1, std::memory_order_relaxed);
}

void* GetThreadSpecific(size_t key) {
  Slot* slot = t_slots.Find(key);
  return slot ? slot->value : nullptr;
}

void SetThreadSpecific(size_t key, void* value,
                       ThreadSpecificDestructor destructor) {
  Slot& slot = t_slots.Ensure(key);
  slot.value = value;
  slot.destructor = destructor;
}

}  // namespace internal
}  // namespace WTF
