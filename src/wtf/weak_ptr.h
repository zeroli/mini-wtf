// WeakPtr / WeakPtrFactory：不延长对象生命周期的弱引用。
//
// 典型场景：异步任务回调时，发起者对象可能已被销毁。
//   class Loader {
//     void Start() { PostTask(BindOnce(&Loader::OnDone, weak_factory_.GetWeakPtr())); }
//     WeakPtrFactory<Loader> weak_factory_{this};  // 必须是最后一个成员！
//   };
// 回调执行时若 Loader 已析构，WeakPtr 为空，回调被安全地跳过。
//
// 实现：工厂持有一个引用计数的 Flag；每个 WeakPtr 也持有该 Flag。
// 工厂析构（或 InvalidateWeakPtrs）时把 Flag 标记为无效，所有 WeakPtr 随之失效。
// Flag 由引用计数管理，所以即使对象已经没了，WeakPtr 读取 Flag 仍是安全的。
//
// 线程规则：WeakPtr 的解引用与失效必须在同一线程（由 ThreadChecker 检查），
// 否则"检查有效 → 使用对象"之间可能被另一线程销毁对象。
#ifndef WTF_WEAK_PTR_H_
#define WTF_WEAK_PTR_H_

#include <atomic>

#include "wtf/allocator/allocator.h"
#include "wtf/assertions.h"
#include "wtf/ref_counted.h"
#include "wtf/threading.h"

namespace WTF {

namespace internal {

class WeakReferenceFlag : public RefCounted<WeakReferenceFlag> {
  USING_FAST_MALLOC(WeakReferenceFlag);

 public:
  bool IsValid() const {
    DCHECK(thread_checker_.CalledOnValidThread());
    return is_valid_.load(std::memory_order_relaxed);
  }
  // 可在任意线程调用：为 false 时一定已失效；为 true 时可能随即被另一线程失效。
  bool MaybeValid() const { return is_valid_.load(std::memory_order_relaxed); }
  void Invalidate() {
    DCHECK(thread_checker_.CalledOnValidThread());
    is_valid_.store(false, std::memory_order_relaxed);
  }

 private:
  // 原子变量只是为了让 MaybeValid() 跨线程读取不构成数据竞争；
  // 真正的"检查后使用"仍必须在绑定线程上进行。
  std::atomic<bool> is_valid_{true};
  ThreadChecker thread_checker_;
};

}  // namespace internal

template <typename T>
class WeakPtrFactory;

template <typename T>
class WeakPtr {
 public:
  WeakPtr() = default;
  WeakPtr(std::nullptr_t) {}  // NOLINT
  // 允许 WeakPtr<Derived> → WeakPtr<Base>。
  template <typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>>
  WeakPtr(const WeakPtr<U>& other)  // NOLINT
      : flag_(other.flag_), ptr_(other.ptr_) {}

  T* get() const { return flag_ && flag_->IsValid() ? ptr_ : nullptr; }
  explicit operator bool() const { return get() != nullptr; }
  T& operator*() const {
    CHECK(get());  // 解引用已失效的 WeakPtr 是安全漏洞，必须 CHECK
    return *ptr_;
  }
  T* operator->() const {
    CHECK(get());
    return ptr_;
  }
  void reset() {
    flag_ = nullptr;
    ptr_ = nullptr;
  }
  // 不检查线程，只判断"可能有效"，可用于跨线程的快速过滤：为 false 时一定已失效。
  bool MaybeValid() const { return flag_ && flag_->MaybeValid(); }

 private:
  template <typename U>
  friend class WeakPtr;
  friend class WeakPtrFactory<T>;

  WeakPtr(scoped_refptr<internal::WeakReferenceFlag> flag, T* ptr)
      : flag_(std::move(flag)), ptr_(ptr) {}

  scoped_refptr<internal::WeakReferenceFlag> flag_;
  T* ptr_ = nullptr;
};

template <typename T>
class WeakPtrFactory {
 public:
  explicit WeakPtrFactory(T* ptr) : ptr_(ptr) {}
  WeakPtrFactory(const WeakPtrFactory&) = delete;
  WeakPtrFactory& operator=(const WeakPtrFactory&) = delete;
  ~WeakPtrFactory() { InvalidateWeakPtrs(); }

  WeakPtr<T> GetWeakPtr() {
    if (!flag_)
      flag_ = MakeRefCounted<internal::WeakReferenceFlag>();
    return WeakPtr<T>(flag_, ptr_);
  }
  // 使所有已发出的 WeakPtr 失效；之后再 GetWeakPtr 会得到新的有效 WeakPtr。
  void InvalidateWeakPtrs() {
    if (flag_) {
      flag_->Invalidate();
      flag_ = nullptr;
    }
  }
  bool HasWeakPtrs() const { return flag_ && !flag_->HasOneRef(); }

 private:
  scoped_refptr<internal::WeakReferenceFlag> flag_;
  T* ptr_;
};

}  // namespace WTF

using WTF::WeakPtr;
using WTF::WeakPtrFactory;

#endif  // WTF_WEAK_PTR_H_
