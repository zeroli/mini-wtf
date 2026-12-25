// WTF::Vector<T, inlineCapacity>：Blink 最常用的容器。
//
// 与 std::vector 的主要区别：
//  1. 内联容量：Vector<T, 16> 内部自带 16 个元素的存储，元素少时完全不分配堆内存。
//     很多临时 Vector（如解析时收集几个属性）因此零分配。
//  2. 32 位大小：头部 16 字节（指针 + capacity + size）。
//  3. VectorTraits 驱动：可重定位类型扩容时整体 memcpy；可 0 初始化的类型 resize 用 memset。
//  4. 后备存储来自 Buffer 分区，并按 slot 实际大小确定容量（"白拿"分配器的零头）。
//  5. operator[] 做 CHECK 边界检查：越界读写是最常见的漏洞来源之一。
#ifndef WTF_VECTOR_H_
#define WTF_VECTOR_H_

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <new>
#include <utility>

#include "wtf/allocator/partitions.h"
#include "wtf/assertions.h"
#include "wtf/checked_numeric.h"
#include "wtf/vector_traits.h"
#include "wtf/wtf_size_t.h"

namespace WTF {

// ---------------------------------------------------------------------------
// VectorTypeOperations：根据 VectorTraits 选择最快的元素操作实现。
// 所有分支都是 if constexpr，编译期就确定，运行时没有任何判断开销。
// ---------------------------------------------------------------------------
template <typename T>
struct VectorTypeOperations {
  using Traits = VectorTraits<T>;

  static void Destruct(T* begin, T* end) {
    if constexpr (Traits::kNeedsDestruction) {
      for (T* p = begin; p != end; ++p)
        p->~T();
    }
  }

  static void Initialize(T* begin, T* end) {
    if constexpr (Traits::kCanInitializeWithMemset) {
      if (begin != end)
        std::memset(static_cast<void*>(begin), 0,
                    reinterpret_cast<char*>(end) - reinterpret_cast<char*>(begin));
    } else {
      for (T* p = begin; p != end; ++p)
        new (p) T();
    }
  }

  // 重定位：把 [src, src_end) 搬到未初始化的 dst，搬完后源区域视为未初始化。
  static void Move(T* src, T* src_end, T* dst) {
    if constexpr (Traits::kCanMoveWithMemcpy) {
      if (src != src_end)
        std::memcpy(static_cast<void*>(dst), static_cast<const void*>(src),
                    reinterpret_cast<char*>(src_end) - reinterpret_cast<char*>(src));
    } else {
      for (; src != src_end; ++src, ++dst) {
        new (dst) T(std::move(*src));
        src->~T();
      }
    }
  }

  // 源与目标可能重叠的重定位（插入/删除时平移元素）。
  static void MoveOverlapping(T* src, T* src_end, T* dst) {
    if constexpr (Traits::kCanMoveWithMemcpy) {
      if (src != src_end)
        std::memmove(static_cast<void*>(dst), static_cast<const void*>(src),
                     reinterpret_cast<char*>(src_end) - reinterpret_cast<char*>(src));
    } else if (dst < src) {
      Move(src, src_end, dst);  // 向前搬：正序逐个即可
    } else {
      // 向后搬：逆序，保证写入位置要么在末尾之外，要么刚刚被析构过。
      for (ptrdiff_t i = src_end - src; i-- > 0;) {
        new (dst + i) T(std::move(src[i]));
        src[i].~T();
      }
    }
  }

  static void UninitializedCopy(const T* src, const T* src_end, T* dst) {
    if constexpr (Traits::kCanCopyWithMemcpy) {
      if (src != src_end)
        std::memcpy(static_cast<void*>(dst), static_cast<const void*>(src),
                    reinterpret_cast<const char*>(src_end) -
                        reinterpret_cast<const char*>(src));
    } else {
      for (; src != src_end; ++src, ++dst)
        new (dst) T(*src);
    }
  }

  static void UninitializedFill(T* dst, T* dst_end, const T& value) {
    if constexpr (Traits::kCanFillWithMemset) {
      std::memset(dst, static_cast<unsigned char>(value), dst_end - dst);
    } else {
      for (; dst != dst_end; ++dst)
        new (dst) T(value);
    }
  }

  static bool Compare(const T* a, const T* b, size_t size) {
    if constexpr (Traits::kCanCompareWithMemcmp) {
      return size == 0 || std::memcmp(a, b, size * sizeof(T)) == 0;
    } else {
      return std::equal(a, a + size, b);
    }
  }
};

// ---------------------------------------------------------------------------
// VectorBuffer：管理后备存储（内联或堆），不关心元素的构造/析构。
// ---------------------------------------------------------------------------
template <typename T, wtf_size_t inlineCapacity>
struct VectorInlineStorage {
  alignas(T) char data[inlineCapacity * sizeof(T)];
  T* Get() { return reinterpret_cast<T*>(data); }
  const T* Get() const { return reinterpret_cast<const T*>(data); }
};
// 无内联容量：空类，借助空基类优化（EBO）不占任何空间。
template <typename T>
struct VectorInlineStorage<T, 0> {
  T* Get() { return nullptr; }
  const T* Get() const { return nullptr; }
};

template <typename T, wtf_size_t inlineCapacity>
class VectorBuffer : private VectorInlineStorage<T, inlineCapacity> {
  using Storage = VectorInlineStorage<T, inlineCapacity>;

 public:
  static constexpr wtf_size_t kMaxCapacity =
      static_cast<wtf_size_t>(std::numeric_limits<wtf_size_t>::max() / 2 / sizeof(T));

  VectorBuffer() : buffer_(InlineBuffer()), capacity_(inlineCapacity) {}

  T* InlineBuffer() { return Storage::Get(); }
  const T* InlineBuffer() const { return Storage::Get(); }
  bool HasOutOfLineBuffer() const {
    return buffer_ && buffer_ != InlineBuffer();
  }
  bool IsInlineOrEmpty() const { return !HasOutOfLineBuffer(); }

  // 分配新的堆缓冲区并据此设置 buffer_/capacity_（不处理旧缓冲区）。
  void AllocateBuffer(wtf_size_t new_capacity) {
    CHECK_LE(new_capacity, kMaxCapacity);
    CheckedNumeric<size_t> bytes = new_capacity;
    bytes *= sizeof(T);
    // 先问分配器"这么多字节实际会给我多大的 slot"，然后把整个 slot 都用作容量。
    size_t actual = Partitions::BufferPotentialCapacity(bytes.ValueOrDie());
    buffer_ = static_cast<T*>(Partitions::BufferMalloc(actual, "Vector"));
    capacity_ = static_cast<wtf_size_t>(
        std::min<size_t>(actual / sizeof(T), kMaxCapacity));
  }

  // 尝试原地扩展堆缓冲区（仅适用于可 memcpy 重定位的元素）。
  void ReallocateBuffer(wtf_size_t new_capacity) {
    DCHECK(HasOutOfLineBuffer());
    CHECK_LE(new_capacity, kMaxCapacity);
    CheckedNumeric<size_t> bytes = new_capacity;
    bytes *= sizeof(T);
    size_t actual = Partitions::BufferPotentialCapacity(bytes.ValueOrDie());
    buffer_ = static_cast<T*>(Partitions::BufferTryRealloc(buffer_, actual, "Vector"));
    capacity_ = static_cast<wtf_size_t>(
        std::min<size_t>(actual / sizeof(T), kMaxCapacity));
  }

  void DeallocateBuffer(T* buffer) {
    if (buffer && buffer != InlineBuffer())
      Partitions::BufferFree(buffer);
  }

  void ResetToInlineBuffer() {
    buffer_ = InlineBuffer();
    capacity_ = inlineCapacity;
  }

 protected:
  T* buffer_;
  wtf_size_t capacity_;
  wtf_size_t size_ = 0;
};

// ---------------------------------------------------------------------------
// Vector
// ---------------------------------------------------------------------------
template <typename T, wtf_size_t inlineCapacity = 0>
class Vector : private VectorBuffer<T, inlineCapacity> {
  using Base = VectorBuffer<T, inlineCapacity>;
  using TypeOperations = VectorTypeOperations<T>;
  using Base::buffer_;
  using Base::capacity_;
  using Base::size_;

 public:
  using value_type = T;
  using ValueType = T;
  using iterator = T*;
  using const_iterator = const T*;
  using reverse_iterator = std::reverse_iterator<iterator>;
  using const_reverse_iterator = std::reverse_iterator<const_iterator>;
  using size_type = wtf_size_t;
  using reference = T&;
  using const_reference = const T&;

  // Blink 的扩容下限：首次分配至少 4 个元素。
  static constexpr wtf_size_t kInitialVectorSize = 4;

  Vector() = default;
  explicit Vector(wtf_size_t size) {
    ReserveInitialCapacity(size);
    size_ = size;
    TypeOperations::Initialize(begin(), end());
  }
  Vector(wtf_size_t size, const T& value) {
    ReserveInitialCapacity(size);
    size_ = size;
    TypeOperations::UninitializedFill(begin(), end(), value);
  }
  Vector(std::initializer_list<T> list) {
    ReserveInitialCapacity(static_cast<wtf_size_t>(list.size()));
    TypeOperations::UninitializedCopy(list.begin(), list.end(), begin());
    size_ = static_cast<wtf_size_t>(list.size());
  }
  Vector(const Vector& other) {
    ReserveInitialCapacity(other.size());
    TypeOperations::UninitializedCopy(other.begin(), other.end(), begin());
    size_ = other.size();
  }
  template <wtf_size_t otherCapacity>
  explicit Vector(const Vector<T, otherCapacity>& other) {
    ReserveInitialCapacity(other.size());
    TypeOperations::UninitializedCopy(other.begin(), other.end(), begin());
    size_ = other.size();
  }
  Vector(Vector&& other) noexcept { MoveFrom(std::move(other)); }

  ~Vector() {
    TypeOperations::Destruct(begin(), end());
    Base::DeallocateBuffer(buffer_);
  }

  Vector& operator=(const Vector& other) {
    if (this == &other)
      return *this;
    // 尽量复用已有缓冲区：已有元素拷贝赋值，多出的部分拷贝构造。
    if (size() > other.size()) {
      Shrink(other.size());
    } else if (other.size() > capacity()) {
      clear();
      reserve(other.size());
    }
    std::copy(other.begin(), other.begin() + size(), begin());
    TypeOperations::UninitializedCopy(other.begin() + size(), other.end(), end());
    size_ = other.size();
    return *this;
  }
  Vector& operator=(Vector&& other) noexcept {
    if (this != &other) {
      TypeOperations::Destruct(begin(), end());
      Base::DeallocateBuffer(buffer_);
      Base::ResetToInlineBuffer();
      size_ = 0;
      MoveFrom(std::move(other));
    }
    return *this;
  }
  Vector& operator=(std::initializer_list<T> list) {
    *this = Vector(list);
    return *this;
  }

  // ---- 访问 ----
  wtf_size_t size() const { return size_; }
  wtf_size_t capacity() const { return capacity_; }
  bool empty() const { return !size_; }
  bool IsEmpty() const { return empty(); }

  T& at(wtf_size_t i) {
    CHECK_LT(i, size());
    return buffer_[i];
  }
  const T& at(wtf_size_t i) const {
    CHECK_LT(i, size());
    return buffer_[i];
  }
  T& operator[](wtf_size_t i) { return at(i); }
  const T& operator[](wtf_size_t i) const { return at(i); }

  T* data() { return buffer_; }
  const T* data() const { return buffer_; }
  iterator begin() { return buffer_; }
  iterator end() { return buffer_ + size_; }
  const_iterator begin() const { return buffer_; }
  const_iterator end() const { return buffer_ + size_; }
  reverse_iterator rbegin() { return reverse_iterator(end()); }
  reverse_iterator rend() { return reverse_iterator(begin()); }
  const_reverse_iterator rbegin() const { return const_reverse_iterator(end()); }
  const_reverse_iterator rend() const { return const_reverse_iterator(begin()); }

  T& front() { return at(0); }
  const T& front() const { return at(0); }
  T& back() { return at(size() - 1); }
  const T& back() const { return at(size() - 1); }

  // ---- 查找 ----
  template <typename U>
  bool Contains(const U& value) const { return Find(value) != kNotFound; }
  template <typename U>
  wtf_size_t Find(const U& value) const {
    for (wtf_size_t i = 0; i < size_; ++i) {
      if (buffer_[i] == value)
        return i;
    }
    return kNotFound;
  }
  template <typename U>
  wtf_size_t ReverseFind(const U& value) const {
    for (wtf_size_t i = size_; i-- > 0;) {
      if (buffer_[i] == value)
        return i;
    }
    return kNotFound;
  }

  // ---- 容量管理 ----
  void reserve(wtf_size_t new_capacity);
  // 仅用于空 Vector：直接分配，无需搬迁。
  void ReserveInitialCapacity(wtf_size_t initial_capacity);
  void shrink_to_fit();

  // ---- 修改 ----
  template <typename U>
  void push_back(U&& value);
  template <typename... Args>
  T& emplace_back(Args&&... args);
  template <typename U>
  void Append(const U* data, wtf_size_t count);
  template <typename U, wtf_size_t c>
  void AppendVector(const Vector<U, c>& other) { Append(other.data(), other.size()); }
  template <typename U>
  void insert(wtf_size_t position, U&& value);
  template <typename U>
  void InsertAt(wtf_size_t position, U&& value) { insert(position, std::forward<U>(value)); }
  template <typename U>
  void push_front(U&& value) { insert(0, std::forward<U>(value)); }
  void EraseAt(wtf_size_t position, wtf_size_t length = 1);
  void pop_back() {
    CHECK(!empty());
    Shrink(size() - 1);
  }
  void clear() { Shrink(0); }
  void resize(wtf_size_t size);
  void Shrink(wtf_size_t size);
  void Grow(wtf_size_t size);
  void Fill(const T& value, wtf_size_t size);
  void Fill(const T& value) { Fill(value, size()); }
  void Reverse() { std::reverse(begin(), end()); }

  void swap(Vector& other);

 private:
  template <typename, wtf_size_t>
  friend class Vector;

  bool IsInBuffer(const void* p) const {
    return p >= static_cast<const void*>(begin()) && p < static_cast<const void*>(end());
  }
  void ExpandCapacity(wtf_size_t new_min_capacity);
  // 扩容；若 ptr 指向旧缓冲区内的元素，返回它在新缓冲区中的地址。
  template <typename U>
  U* ExpandCapacity(wtf_size_t new_min_capacity, U* ptr);
  void MoveFrom(Vector&& other);
};

// ---- 实现 ----

template <typename T, wtf_size_t c>
void Vector<T, c>::MoveFrom(Vector&& other) {
  DCHECK(empty());
  if (other.HasOutOfLineBuffer()) {
    // 对方在堆上：直接偷指针，O(1)。
    buffer_ = other.buffer_;
    capacity_ = other.capacity_;
    size_ = other.size_;
  } else if constexpr (c > 0) {
    // 对方用的是内联缓冲区：只能逐个搬元素（内联容量相同，必然放得下）。
    // c == 0 时没有内联缓冲区，这条路径只会遇到空 Vector；用 if constexpr 剪掉，
    // 免得 GCC 在 Release 下对"空指针 memcpy"误报 -Wnonnull。
    TypeOperations::Move(other.begin(), other.end(), begin());
    size_ = other.size_;
  }
  other.ResetToInlineBuffer();
  other.size_ = 0;
}

template <typename T, wtf_size_t c>
void Vector<T, c>::ReserveInitialCapacity(wtf_size_t initial_capacity) {
  DCHECK(!size_);
  DCHECK(capacity_ == c);
  if (initial_capacity > c)
    Base::AllocateBuffer(initial_capacity);
}

template <typename T, wtf_size_t c>
void Vector<T, c>::reserve(wtf_size_t new_capacity) {
  if (UNLIKELY(new_capacity <= capacity()))
    return;
  if constexpr (VectorTraits<T>::kCanMoveWithMemcpy) {
    // 可重定位类型 + 已在堆上：用 realloc，分配器有机会原地扩展，省掉一次拷贝。
    if (Base::HasOutOfLineBuffer()) {
      Base::ReallocateBuffer(new_capacity);
      return;
    }
  }
  if constexpr (c == 0) {
    // 无内联缓冲区且尚未分配：没有元素需要搬迁。
    if (!buffer_) {
      Base::AllocateBuffer(new_capacity);
      return;
    }
  }
  T* old_buffer = begin();
  T* old_end = end();
  Base::AllocateBuffer(new_capacity);
  TypeOperations::Move(old_buffer, old_end, begin());
  Base::DeallocateBuffer(old_buffer);
}

template <typename T, wtf_size_t c>
void Vector<T, c>::shrink_to_fit() {
  if (!Base::HasOutOfLineBuffer() || size_ == capacity_)
    return;
  T* old_buffer = begin();
  T* old_end = end();
  if (size_ <= c) {
    Base::ResetToInlineBuffer();  // 元素放得进内联缓冲区：回到零堆分配状态
  } else {
    // 已经是能装下 size_ 的最小 slot：重新分配也不会变小。
    if (Partitions::BufferPotentialCapacity(size_t{size_} * sizeof(T)) >=
        size_t{capacity_} * sizeof(T))
      return;
    Base::AllocateBuffer(size_);
  }
  TypeOperations::Move(old_buffer, old_end, begin());
  Base::DeallocateBuffer(old_buffer);
}

// 扩容策略：至少扩到 new_min_capacity，且至少增长 25%（Blink 的选择；
// std::vector 常见实现是 1.5x 或 2x）。增长率越低，内存浪费越少，但搬迁越频繁。
template <typename T, wtf_size_t c>
NOINLINE void Vector<T, c>::ExpandCapacity(wtf_size_t new_min_capacity) {
  wtf_size_t old_capacity = capacity();
  CheckedNumeric<wtf_size_t> grown = old_capacity;
  grown += old_capacity / 4 + 1;
  wtf_size_t expanded = grown.ValueOrDefault(Base::kMaxCapacity);
  reserve(std::max(new_min_capacity, std::max(kInitialVectorSize, expanded)));
}

template <typename T, wtf_size_t c>
template <typename U>
U* Vector<T, c>::ExpandCapacity(wtf_size_t new_min_capacity, U* ptr) {
  // 经典陷阱：v.push_back(v[0]) —— 参数引用的是旧缓冲区中的元素，扩容后就悬空了。
  if (!IsInBuffer(ptr)) {
    ExpandCapacity(new_min_capacity);
    return ptr;
  }
  size_t index = reinterpret_cast<const char*>(ptr) - reinterpret_cast<const char*>(begin());
  ExpandCapacity(new_min_capacity);
  return reinterpret_cast<U*>(reinterpret_cast<char*>(begin()) + index);
}

template <typename T, wtf_size_t c>
template <typename U>
ALWAYS_INLINE void Vector<T, c>::push_back(U&& value) {
  if (LIKELY(size() != capacity())) {
    new (end()) T(std::forward<U>(value));
    ++size_;
    return;
  }
  // 冷路径：扩容并修正可能的别名指针。
  auto* ptr = &value;
  ptr = ExpandCapacity(size() + 1, ptr);
  new (end()) T(std::forward<U>(*ptr));
  ++size_;
}

template <typename T, wtf_size_t c>
template <typename... Args>
T& Vector<T, c>::emplace_back(Args&&... args) {
  if (UNLIKELY(size() == capacity())) {
    // 参数可能引用自身元素：先构造临时对象再扩容。
    T tmp(std::forward<Args>(args)...);
    ExpandCapacity(size() + 1);
    new (end()) T(std::move(tmp));
  } else {
    new (end()) T(std::forward<Args>(args)...);
  }
  return buffer_[size_++];
}

template <typename T, wtf_size_t c>
template <typename U>
void Vector<T, c>::Append(const U* data, wtf_size_t count) {
  CheckedNumeric<wtf_size_t> new_size = size_;
  new_size += count;
  if (new_size.ValueOrDie() > capacity())
    data = ExpandCapacity(new_size.ValueOrDie(), data);
  T* dest = end();
  if constexpr (std::is_same_v<std::remove_cv_t<U>, T>) {
    TypeOperations::UninitializedCopy(data, data + count, dest);
  } else {
    for (wtf_size_t i = 0; i < count; ++i)
      new (dest + i) T(data[i]);
  }
  size_ = new_size.ValueOrDie();
}

template <typename T, wtf_size_t c>
template <typename U>
void Vector<T, c>::insert(wtf_size_t position, U&& value) {
  CHECK_LE(position, size());
  if (IsInBuffer(&value)) {
    // 被插入的值就在本 Vector 里：平移元素会改变它，先拷贝一份。
    T copy(std::forward<U>(value));
    insert(position, std::move(copy));
    return;
  }
  if (size() == capacity())
    ExpandCapacity(size() + 1);
  T* spot = begin() + position;
  TypeOperations::MoveOverlapping(spot, end(), spot + 1);
  new (spot) T(std::forward<U>(value));
  ++size_;
}

template <typename T, wtf_size_t c>
void Vector<T, c>::EraseAt(wtf_size_t position, wtf_size_t length) {
  CHECK_LE(position, size());
  CHECK_LE(length, size() - position);
  T* begin_spot = begin() + position;
  T* end_spot = begin_spot + length;
  TypeOperations::Destruct(begin_spot, end_spot);
  TypeOperations::MoveOverlapping(end_spot, end(), begin_spot);
  size_ -= length;
}

template <typename T, wtf_size_t c>
void Vector<T, c>::Shrink(wtf_size_t size) {
  CHECK_LE(size, size_);
  TypeOperations::Destruct(begin() + size, end());
  size_ = size;
}

template <typename T, wtf_size_t c>
void Vector<T, c>::Grow(wtf_size_t size) {
  DCHECK_GE(size, size_);
  if (size > capacity())
    ExpandCapacity(size);
  TypeOperations::Initialize(end(), begin() + size);
  size_ = size;
}

template <typename T, wtf_size_t c>
void Vector<T, c>::resize(wtf_size_t size) {
  if (size <= size_)
    Shrink(size);
  else
    Grow(size);
}

template <typename T, wtf_size_t c>
void Vector<T, c>::Fill(const T& value, wtf_size_t new_size) {
  if (size() > new_size) {
    Shrink(new_size);
  } else if (new_size > capacity()) {
    clear();
    reserve(new_size);
  }
  std::fill(begin(), end(), value);
  TypeOperations::UninitializedFill(end(), begin() + new_size, value);
  size_ = new_size;
}

template <typename T, wtf_size_t c>
void Vector<T, c>::swap(Vector& other) {
  if (Base::HasOutOfLineBuffer() && other.HasOutOfLineBuffer()) {
    std::swap(buffer_, other.buffer_);
    std::swap(capacity_, other.capacity_);
    std::swap(size_, other.size_);
    return;
  }
  if constexpr (c == 0) {
    // 无内联缓冲区：总可以直接交换指针（空 Vector 的 buffer_ 为 nullptr）。
    std::swap(buffer_, other.buffer_);
    std::swap(capacity_, other.capacity_);
    std::swap(size_, other.size_);
  } else {
    Vector tmp(std::move(other));
    other = std::move(*this);
    *this = std::move(tmp);
  }
}

template <typename T, wtf_size_t ca, wtf_size_t cb>
bool operator==(const Vector<T, ca>& a, const Vector<T, cb>& b) {
  return a.size() == b.size() &&
         VectorTypeOperations<T>::Compare(a.data(), b.data(), a.size());
}
template <typename T, wtf_size_t ca, wtf_size_t cb>
bool operator!=(const Vector<T, ca>& a, const Vector<T, cb>& b) {
  return !(a == b);
}

template <typename T, wtf_size_t c>
void swap(Vector<T, c>& a, Vector<T, c>& b) {
  a.swap(b);
}

}  // namespace WTF

using WTF::Vector;

#endif  // WTF_VECTOR_H_
