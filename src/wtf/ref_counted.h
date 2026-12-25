// 引用计数：RefCounted / ThreadSafeRefCounted / scoped_refptr。
//
// Blink 中大量非 GC 对象（StringImpl、各种 Resource、SharedBuffer……）使用侵入式
// 引用计数：计数器存放在对象内部，而不是像 std::shared_ptr 那样另外分配控制块。
//
//   std::shared_ptr<T>：指针 = 2 个字（对象指针 + 控制块指针），make_shared 之外
//                       还需额外分配；计数总是原子的。
//   scoped_refptr<T>  ：指针 = 1 个字；计数在对象内；线程不安全版本是普通 ++/--。
//
// "Adoption"（领养）规则：
//   对象创建后计数为 1，必须立刻交给 AdoptRef() 得到第一个 scoped_refptr，
//   AdoptRef 不会再 +1。这样避免了"创建时为 0、第一次包装时 +1"之间
//   出现计数为 0 的危险窗口（例如构造函数里把 this 交给别人后又被释放）。
//   推荐写法：auto obj = WTF::MakeRefCounted<Foo>(args...);
#ifndef WTF_REF_COUNTED_H_
#define WTF_REF_COUNTED_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "wtf/assertions.h"
#include "wtf/hash_table_deleted_value_type.h"
#include "wtf/threading.h"

template <typename T>
class scoped_refptr;

namespace WTF {

// AdoptRef 使用的标签。
struct AdoptRefTag {};

template <typename T>
scoped_refptr<T> AdoptRef(T* obj);

namespace internal {

// 非线程安全的引用计数基类（非模板部分，避免代码膨胀）。
class RefCountedBase {
 public:
  bool HasOneRef() const { return ref_count_ == 1; }
  bool HasAtLeastOneRef() const { return ref_count_ >= 1; }

 protected:
  RefCountedBase() = default;
  ~RefCountedBase() {
#if WTF_DCHECK_IS_ON
    DCHECK(in_dtor_);  // 只能通过 Release() 销毁，禁止直接 delete
#endif
  }
  RefCountedBase(const RefCountedBase&) = delete;
  RefCountedBase& operator=(const RefCountedBase&) = delete;

  void AddRef() const {
#if WTF_DCHECK_IS_ON
    DCHECK(!needs_adoption_);  // 尚未 AdoptRef 就被引用
    DCHECK(!in_dtor_);
    DCHECK(thread_checker_.CalledOnValidThread());
#endif
    ++ref_count_;
  }

  // 返回 true 表示计数归零，调用者应销毁对象。
  bool Release() const {
#if WTF_DCHECK_IS_ON
    DCHECK(!needs_adoption_);
    DCHECK(!in_dtor_);
    DCHECK(thread_checker_.CalledOnValidThread());
#endif
    DCHECK_GT(ref_count_, 0u);
    if (--ref_count_ == 0) {
#if WTF_DCHECK_IS_ON
      in_dtor_ = true;
#endif
      return true;
    }
    return false;
  }

  void Adopted() const {
#if WTF_DCHECK_IS_ON
    DCHECK(needs_adoption_);
    needs_adoption_ = false;
#endif
  }

 private:
  mutable uint32_t ref_count_ = 1;
#if WTF_DCHECK_IS_ON
  mutable bool needs_adoption_ = true;
  mutable bool in_dtor_ = false;
  ThreadChecker thread_checker_;
#endif

  template <typename U>
  friend scoped_refptr<U> WTF::AdoptRef(U*);
};

// 线程安全版本：计数使用原子操作。
class ThreadSafeRefCountedBase {
 public:
  bool HasOneRef() const {
    return ref_count_.load(std::memory_order_acquire) == 1;
  }
  bool HasAtLeastOneRef() const {
    return ref_count_.load(std::memory_order_relaxed) >= 1;
  }

 protected:
  ThreadSafeRefCountedBase() = default;
  ~ThreadSafeRefCountedBase() {
#if WTF_DCHECK_IS_ON
    DCHECK(in_dtor_);
#endif
  }
  ThreadSafeRefCountedBase(const ThreadSafeRefCountedBase&) = delete;
  ThreadSafeRefCountedBase& operator=(const ThreadSafeRefCountedBase&) = delete;

  void AddRef() const {
#if WTF_DCHECK_IS_ON
    DCHECK(!needs_adoption_);
#endif
    // 增加引用只需 relaxed：调用者已经持有一个引用，对象不可能同时被销毁，
    // 因此不需要与其他内存操作建立先后关系。
    ref_count_.fetch_add(1, std::memory_order_relaxed);
  }

  bool Release() const {
#if WTF_DCHECK_IS_ON
    DCHECK(!needs_adoption_);
#endif
    // 减少引用需要 acq_rel：
    //   release —— 本线程对对象的所有写，必须在计数减少之前对其他线程可见；
    //   acquire —— 最后一个减到 0 的线程，必须看到其他线程的所有写，才能安全析构。
    if (ref_count_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
#if WTF_DCHECK_IS_ON
      in_dtor_ = true;
#endif
      return true;
    }
    return false;
  }

  void Adopted() const {
#if WTF_DCHECK_IS_ON
    DCHECK(needs_adoption_);
    needs_adoption_ = false;
#endif
  }

 private:
  mutable std::atomic<uint32_t> ref_count_{1};
#if WTF_DCHECK_IS_ON
  mutable bool needs_adoption_ = true;
  mutable bool in_dtor_ = false;
#endif

  template <typename U>
  friend scoped_refptr<U> WTF::AdoptRef(U*);
};

}  // namespace internal

// 默认的销毁策略：delete。可以自定义 Traits 改为"回收到对象池"等。
template <typename T>
struct DefaultRefCountedTraits {
  static void Destruct(const T* x) { delete x; }
};

// CRTP：template <class T> class Foo : public RefCounted<Foo> {...}
// Release() 中需要以 T* 的身份 delete，以调用正确的（可能非虚的）析构函数。
template <typename T, typename Traits = DefaultRefCountedTraits<T>>
class RefCounted : public internal::RefCountedBase {
 public:
  void AddRef() const { RefCountedBase::AddRef(); }
  void Release() const {
    if (RefCountedBase::Release())
      Traits::Destruct(static_cast<const T*>(this));
  }

 protected:
  RefCounted() = default;
  ~RefCounted() = default;
  friend struct DefaultRefCountedTraits<T>;
};

template <typename T, typename Traits = DefaultRefCountedTraits<T>>
class ThreadSafeRefCounted : public internal::ThreadSafeRefCountedBase {
 public:
  void AddRef() const { ThreadSafeRefCountedBase::AddRef(); }
  void Release() const {
    if (ThreadSafeRefCountedBase::Release())
      Traits::Destruct(static_cast<const T*>(this));
  }

 protected:
  ThreadSafeRefCounted() = default;
  ~ThreadSafeRefCounted() = default;
  friend struct DefaultRefCountedTraits<T>;
};

}  // namespace WTF

// scoped_refptr<T>：持有一个引用的智能指针。只要求 T 提供 AddRef()/Release()。
template <typename T>
class scoped_refptr {
 public:
  using element_type = T;

  constexpr scoped_refptr() = default;
  constexpr scoped_refptr(std::nullptr_t) {}  // NOLINT
  // 从裸指针构造：+1。
  scoped_refptr(T* p) : ptr_(p) {  // NOLINT
    if (ptr_)
      ptr_->AddRef();
  }
  scoped_refptr(const scoped_refptr& r) : scoped_refptr(r.ptr_) {}
  template <typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>>
  scoped_refptr(const scoped_refptr<U>& r) : scoped_refptr(r.get()) {}  // NOLINT
  // 移动：不改变计数，这是 scoped_refptr 应尽量 std::move 传递的原因。
  scoped_refptr(scoped_refptr&& r) noexcept : ptr_(r.ptr_) { r.ptr_ = nullptr; }
  template <typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>>
  scoped_refptr(scoped_refptr<U>&& r) noexcept : ptr_(r.release()) {}  // NOLINT

  // 哈希表墓碑：存一个不可能的指针值 -1，不触碰引用计数；墓碑永远不会被析构。
  explicit scoped_refptr(WTF::HashTableDeletedValueType)
      : ptr_(HashTableDeletedValue()) {}
  bool IsHashTableDeletedValue() const { return ptr_ == HashTableDeletedValue(); }

  ~scoped_refptr() {
    if (ptr_)
      ptr_->Release();
  }

  scoped_refptr& operator=(std::nullptr_t) {
    reset();
    return *this;
  }
  scoped_refptr& operator=(T* p) { return *this = scoped_refptr(p); }
  // copy-and-swap：天然处理自赋值，且异常安全。
  scoped_refptr& operator=(scoped_refptr r) noexcept {
    swap(r);
    return *this;
  }

  T* get() const { return ptr_; }
  T& operator*() const {
    DCHECK(ptr_);
    return *ptr_;
  }
  T* operator->() const {
    DCHECK(ptr_);
    return ptr_;
  }
  explicit operator bool() const { return ptr_ != nullptr; }

  void reset() { scoped_refptr().swap(*this); }
  // 放弃所有权但不减少计数，返回裸指针。
  [[nodiscard]] T* release() {
    T* p = ptr_;
    ptr_ = nullptr;
    return p;
  }
  void swap(scoped_refptr& r) noexcept { std::swap(ptr_, r.ptr_); }

  template <typename U>
  bool operator==(const scoped_refptr<U>& rhs) const { return ptr_ == rhs.get(); }
  template <typename U>
  bool operator!=(const scoped_refptr<U>& rhs) const { return !(*this == rhs); }
  bool operator==(std::nullptr_t) const { return !ptr_; }
  bool operator!=(std::nullptr_t) const { return ptr_; }

 private:
  template <typename U>
  friend scoped_refptr<U> WTF::AdoptRef(U*);

  // 领养构造：不 +1。
  scoped_refptr(T* p, WTF::AdoptRefTag) : ptr_(p) {}

  static T* HashTableDeletedValue() { return reinterpret_cast<T*>(-1); }

  T* ptr_ = nullptr;
};

namespace WTF {

template <typename T>
scoped_refptr<T> AdoptRef(T* obj) {
  DCHECK(obj);
  DCHECK(obj->HasOneRef());
  obj->Adopted();
  return scoped_refptr<T>(obj, AdoptRefTag());
}

template <typename T, typename... Args>
scoped_refptr<T> MakeRefCounted(Args&&... args) {
  return AdoptRef(new T(std::forward<Args>(args)...));
}

// 为已有对象再添加一个引用。
template <typename T>
scoped_refptr<T> WrapRefCounted(T* t) {
  return scoped_refptr<T>(t);
}

}  // namespace WTF

using WTF::RefCounted;
using WTF::ThreadSafeRefCounted;

#endif  // WTF_REF_COUNTED_H_
