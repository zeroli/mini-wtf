// WTF::Deque<T, inlineCapacity>：基于环形缓冲区（ring buffer）的双端队列。
//
// 与 std::deque 的对比：
//  - std::deque（libstdc++）用"分段数组 + 中控 map"实现，每 512 字节一块，
//    即便只放一个元素也要分配 map 和一个块（约 600 字节），迭代需要跨块判断。
//  - WTF::Deque 只有一块连续缓冲区，首尾两个游标绕圈走：
//        [ . . . 3 4 5 . . ]       start_=3, size_=3（未绕回）
//        [ 7 8 . . . . 5 6 ]       start_=6, size_=4（绕回）
//    头部大小与 Vector 相同（指针 + 容量 + 起点 + 大小），并支持内联容量。
//  - 代价：扩容时需要把元素"拉直"搬到新缓冲区；不提供引用稳定性。
//
// 实现复用 VectorBuffer（分配策略、内联存储、slot 零头）与 VectorTypeOperations（traits 加速）。
// 注：Blink 的实现用 start_/end_ 两个下标并永远空出一个槽来区分"空"和"满"；
// 这里用 start_/size_，可以用满全部容量，代价是取尾部下标时多一次加法。
#ifndef WTF_DEQUE_H_
#define WTF_DEQUE_H_

#include <iterator>
#include <utility>

#include "wtf/vector.h"

namespace WTF {

template <typename T, wtf_size_t inlineCapacity = 0>
class Deque : private VectorBuffer<T, inlineCapacity> {
  using Base = VectorBuffer<T, inlineCapacity>;
  using TypeOperations = VectorTypeOperations<T>;
  using Base::buffer_;
  using Base::capacity_;
  using Base::size_;

  template <typename DequeType, typename ValueType>
  class IteratorBase;

 public:
  using value_type = T;
  using ValueType = T;
  using size_type = wtf_size_t;
  using reference = T&;
  using const_reference = const T&;
  using iterator = IteratorBase<Deque, T>;
  using const_iterator = IteratorBase<const Deque, const T>;
  using reverse_iterator = std::reverse_iterator<iterator>;
  using const_reverse_iterator = std::reverse_iterator<const_iterator>;

  // 首次分配的最小容量（Blink 同样取 16）。
  static constexpr wtf_size_t kMinimumCapacity = 16;

  Deque() = default;
  Deque(const Deque& other) { CopyFrom(other); }
  Deque(Deque&& other) noexcept { MoveFrom(std::move(other)); }
  ~Deque() { DestroyAll(); }

  Deque& operator=(const Deque& other) {
    if (this != &other) {
      Deque copy(other);
      swap(copy);
    }
    return *this;
  }
  Deque& operator=(Deque&& other) noexcept {
    if (this != &other) {
      DestroyAll();
      Base::ResetToInlineBuffer();
      start_ = 0;
      size_ = 0;
      MoveFrom(std::move(other));
    }
    return *this;
  }

  void swap(Deque& other) {
    if (this == &other)
      return;
    if (!Base::IsInlineOrEmpty() && !other.IsInlineOrEmpty()) {
      // 双方都在堆上：交换四个字段即可，O(1)。
      std::swap(buffer_, other.buffer_);
      std::swap(capacity_, other.capacity_);
      std::swap(start_, other.start_);
      std::swap(size_, other.size_);
      return;
    }
    // 涉及内联缓冲区：只能逐个搬元素。
    Deque tmp(std::move(other));
    other = std::move(*this);
    *this = std::move(tmp);
  }

  wtf_size_t size() const { return size_; }
  bool empty() const { return size_ == 0; }
  wtf_size_t capacity() const { return capacity_; }

  T& operator[](wtf_size_t i) {
    CHECK_LT(i, size_);
    return buffer_[Physical(i)];
  }
  const T& operator[](wtf_size_t i) const {
    CHECK_LT(i, size_);
    return buffer_[Physical(i)];
  }
  T& at(wtf_size_t i) { return (*this)[i]; }
  const T& at(wtf_size_t i) const { return (*this)[i]; }

  T& front() { return (*this)[0]; }
  const T& front() const { return (*this)[0]; }
  T& back() { return (*this)[size_ - 1]; }
  const T& back() const { return (*this)[size_ - 1]; }
  T& first() { return front(); }
  T& last() { return back(); }

  template <typename U>
  void push_back(U&& value) { emplace_back(std::forward<U>(value)); }
  template <typename U>
  void push_front(U&& value) { emplace_front(std::forward<U>(value)); }
  void Append(T value) { emplace_back(std::move(value)); }
  void Prepend(T value) { emplace_front(std::move(value)); }

  template <typename... Args>
  T& emplace_back(Args&&... args) {
    if (size_ == capacity_) {
      // 参数可能引用自身元素（d.push_back(d.front())），扩容会使引用悬空，
      // 所以满了的时候先构造一个临时对象，再扩容、再搬入。
      T tmp(std::forward<Args>(args)...);
      ExpandCapacity();
      return *new (&buffer_[Physical(size_++)]) T(std::move(tmp));
    }
    return *new (&buffer_[Physical(size_++)]) T(std::forward<Args>(args)...);
  }

  template <typename... Args>
  T& emplace_front(Args&&... args) {
    if (size_ == capacity_) {
      T tmp(std::forward<Args>(args)...);
      ExpandCapacity();
      return EmplaceFrontNoExpand(std::move(tmp));
    }
    return EmplaceFrontNoExpand(std::forward<Args>(args)...);
  }

  void pop_front() {
    CHECK(!empty());
    buffer_[start_].~T();
    start_ = Wrap(start_ + 1);
    --size_;
    if (size_ == 0)
      start_ = 0;
  }
  void pop_back() {
    CHECK(!empty());
    buffer_[Physical(size_ - 1)].~T();
    --size_;
    if (size_ == 0)
      start_ = 0;
  }
  void RemoveFirst() { pop_front(); }
  void RemoveLast() { pop_back(); }

  T TakeFirst() {
    T result = std::move(front());
    pop_front();
    return result;
  }
  T TakeLast() {
    T result = std::move(back());
    pop_back();
    return result;
  }

  // 销毁所有元素并释放堆缓冲区（回到内联缓冲区）。
  void clear() {
    DestroyAll();
    Base::ResetToInlineBuffer();
    start_ = 0;
    size_ = 0;
  }

  iterator begin() { return iterator(this, 0); }
  iterator end() { return iterator(this, size_); }
  const_iterator begin() const { return const_iterator(this, 0); }
  const_iterator end() const { return const_iterator(this, size_); }
  reverse_iterator rbegin() { return reverse_iterator(end()); }
  reverse_iterator rend() { return reverse_iterator(begin()); }
  const_reverse_iterator rbegin() const { return const_reverse_iterator(end()); }
  const_reverse_iterator rend() const { return const_reverse_iterator(begin()); }

  template <typename U>
  const_iterator find(const U& value) const {
    for (wtf_size_t i = 0; i < size_; ++i) {
      if (buffer_[Physical(i)] == value)
        return const_iterator(this, i);
    }
    return end();
  }
  template <typename U>
  bool Contains(const U& value) const { return find(value) != end(); }

  // 仅用于测试/文档：返回第 0 个元素所在的物理下标。
  wtf_size_t StartIndexForTesting() const { return start_; }

 private:
  // 逻辑下标 → 物理下标。容量不一定是 2 的幂（为了利用 slot 零头），
  // 所以用一次比较 + 减法代替取模；start_ < capacity_ 且 i < capacity_，和不会超过 2*capacity。
  wtf_size_t Wrap(wtf_size_t index) const {
    return index >= capacity_ ? index - capacity_ : index;
  }
  wtf_size_t Physical(wtf_size_t i) const { return Wrap(start_ + i); }

  template <typename... Args>
  T& EmplaceFrontNoExpand(Args&&... args) {
    wtf_size_t new_start = start_ == 0 ? capacity_ - 1 : start_ - 1;
    T* slot = new (&buffer_[new_start]) T(std::forward<Args>(args)...);
    start_ = new_start;
    ++size_;
    return *slot;
  }

  // 环形缓冲区中的元素最多分成两段连续区间：[start_, 尾) 与 [0, 绕回部分)。
  template <typename Buffer, typename F>
  static void ForEachSegment(Buffer* buffer, wtf_size_t start, wtf_size_t size,
                             wtf_size_t capacity, F&& f) {
    if (size == 0)
      return;
    wtf_size_t first_len = std::min(size, capacity - start);
    f(buffer + start, buffer + start + first_len);
    if (first_len < size)
      f(buffer, buffer + (size - first_len));
  }

  void DestroyAll() {
    ForEachSegment(buffer_, start_, size_, capacity_,
                   [](T* b, T* e) { TypeOperations::Destruct(b, e); });
    Base::DeallocateBuffer(buffer_);
  }

  // 扩容：分配更大的缓冲区，把两段元素按逻辑顺序"拉直"搬到新缓冲区开头。
  void ExpandCapacity() {
    wtf_size_t old_capacity = capacity_;
    CheckedNumeric<wtf_size_t> grown = old_capacity;
    grown += old_capacity / 4 + 1;
    wtf_size_t new_capacity =
        std::max(kMinimumCapacity, grown.ValueOrDefault(Base::kMaxCapacity));

    T* old_buffer = buffer_;
    Base::AllocateBuffer(new_capacity);
    T* dst = buffer_;
    ForEachSegment(old_buffer, start_, size_, old_capacity, [&dst](T* b, T* e) {
      TypeOperations::Move(b, e, dst);
      dst += e - b;
    });
    start_ = 0;
    Base::DeallocateBuffer(old_buffer);
  }

  void ReserveForCopy(wtf_size_t n) {
    if (n > capacity_)
      Base::AllocateBuffer(std::max(n, kMinimumCapacity));
  }

  void CopyFrom(const Deque& other) {
    ReserveForCopy(other.size_);
    T* dst = buffer_;
    ForEachSegment(other.buffer_, other.start_, other.size_, other.capacity_,
                   [&dst](const T* b, const T* e) {
                     TypeOperations::UninitializedCopy(b, e, dst);
                     dst += e - b;
                   });
    start_ = 0;
    size_ = other.size_;
  }

  // 前置条件：*this 为空且处于内联缓冲区状态。
  void MoveFrom(Deque&& other) {
    if (other.HasOutOfLineBuffer()) {
      // 对方在堆上：直接偷走缓冲区，O(1)。
      buffer_ = other.buffer_;
      capacity_ = other.capacity_;
      start_ = other.start_;
      size_ = other.size_;
      other.ResetToInlineBuffer();
      other.start_ = 0;
      other.size_ = 0;
      return;
    }
    // 对方在内联缓冲区：元素必须逐个搬过来（内联容量相同，一定放得下）。
    // 无内联容量时，"不在堆上"就意味着为空，无需搬迁。
    if constexpr (inlineCapacity == 0)
      return;
    T* dst = buffer_;
    ForEachSegment(other.buffer_, other.start_, other.size_, other.capacity_,
                   [&dst](T* b, T* e) {
                     TypeOperations::Move(b, e, dst);
                     dst += e - b;
                   });
    start_ = 0;
    size_ = other.size_;
    other.start_ = 0;
    other.size_ = 0;
  }

  wtf_size_t start_ = 0;

  // 迭代器只保存"容器指针 + 逻辑下标"，解引用时换算物理下标。
  // 这样 begin()/end() 判等很简单，而且天然支持随机访问。
  template <typename DequeType, typename ValueType>
  class IteratorBase {
   public:
    using iterator_category = std::random_access_iterator_tag;
    using value_type = std::remove_const_t<ValueType>;
    using difference_type = ptrdiff_t;
    using pointer = ValueType*;
    using reference = ValueType&;

    IteratorBase() = default;
    IteratorBase(DequeType* deque, wtf_size_t index) : deque_(deque), index_(index) {}
    // 允许 iterator → const_iterator 的隐式转换。
    template <typename D, typename V,
              typename = std::enable_if_t<std::is_convertible_v<D*, DequeType*>>>
    IteratorBase(const IteratorBase<D, V>& other)
        : deque_(other.deque_), index_(other.index_) {}

    reference operator*() const { return (*deque_)[index_]; }
    pointer operator->() const { return &(*deque_)[index_]; }
    reference operator[](difference_type n) const { return (*deque_)[index_ + n]; }

    IteratorBase& operator++() { ++index_; return *this; }
    IteratorBase operator++(int) { auto t = *this; ++index_; return t; }
    IteratorBase& operator--() { --index_; return *this; }
    IteratorBase operator--(int) { auto t = *this; --index_; return t; }
    IteratorBase& operator+=(difference_type n) { index_ += n; return *this; }
    IteratorBase& operator-=(difference_type n) { index_ -= n; return *this; }
    friend IteratorBase operator+(IteratorBase it, difference_type n) { return it += n; }
    friend IteratorBase operator+(difference_type n, IteratorBase it) { return it += n; }
    friend IteratorBase operator-(IteratorBase it, difference_type n) { return it -= n; }
    friend difference_type operator-(const IteratorBase& a, const IteratorBase& b) {
      return static_cast<difference_type>(a.index_) - static_cast<difference_type>(b.index_);
    }
    friend bool operator==(const IteratorBase& a, const IteratorBase& b) {
      DCHECK(a.deque_ == b.deque_);
      return a.index_ == b.index_;
    }
    friend bool operator!=(const IteratorBase& a, const IteratorBase& b) { return !(a == b); }
    friend bool operator<(const IteratorBase& a, const IteratorBase& b) { return a.index_ < b.index_; }
    friend bool operator>(const IteratorBase& a, const IteratorBase& b) { return b < a; }
    friend bool operator<=(const IteratorBase& a, const IteratorBase& b) { return !(b < a); }
    friend bool operator>=(const IteratorBase& a, const IteratorBase& b) { return !(a < b); }

   private:
    template <typename, typename>
    friend class IteratorBase;

    DequeType* deque_ = nullptr;
    wtf_size_t index_ = 0;
  };
};

template <typename T, wtf_size_t c>
bool operator==(const Deque<T, c>& a, const Deque<T, c>& b) {
  if (a.size() != b.size())
    return false;
  for (wtf_size_t i = 0; i < a.size(); ++i) {
    if (!(a[i] == b[i]))
      return false;
  }
  return true;
}
template <typename T, wtf_size_t c>
bool operator!=(const Deque<T, c>& a, const Deque<T, c>& b) {
  return !(a == b);
}

template <typename T, wtf_size_t c>
void swap(Deque<T, c>& a, Deque<T, c>& b) {
  a.swap(b);
}

}  // namespace WTF

using WTF::Deque;

#endif  // WTF_DEQUE_H_
