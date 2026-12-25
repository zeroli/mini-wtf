// WTF::LinkedHashSet<T>：保持插入顺序的哈希集合（相当于 Java 的 LinkedHashSet）。
//
// 实现采用现代 Blink 的方案（2021 年后）：
//
//   HashMap<T, wtf_size_t>        值 → 链表节点下标，负责 O(1) 查找
//   VectorBackedLinkedList<T>     所有节点放在一个 Vector 里，用"下标"而不是指针相连
//
// 为什么不用"节点指针"的经典双向链表？
//  - 指针链表每个节点一次 malloc，遍历时到处跳；Vector 存节点内存连续、分配次数 O(log n)；
//  - 下标在 Vector 扩容后依然有效，指针则全部失效；
//  - 旧版 Blink 把 prev/next 指针塞进 HashTable 的桶里，导致 rehash 时要修补所有指针，
//    而且无法与 Oilpan GC 良好配合——这正是它被重写的原因。
//
// 代价：值在 HashMap 与链表中各存一份，所以 T 必须可拷贝（unique_ptr 不行）。
#ifndef WTF_LINKED_HASH_SET_H_
#define WTF_LINKED_HASH_SET_H_

#include <initializer_list>
#include <iterator>
#include <limits>
#include <type_traits>
#include <utility>

#include "wtf/hash_map.h"
#include "wtf/vector.h"

namespace WTF {

// 用 Vector 承载的双向循环链表。下标 0 是哨兵（anchor）：
//   anchor.next = 头结点，anchor.prev = 尾结点；空链表时两者都指向 anchor 自己。
// 被删除的节点进入空闲链表（用 next 串起来），下次插入时复用，Vector 只增不减。
template <typename T, typename Traits = HashTraits<T>>
class VectorBackedLinkedList {
 public:
  static constexpr wtf_size_t kAnchor = 0;
  static constexpr wtf_size_t kNoFreeNode = std::numeric_limits<wtf_size_t>::max();

  VectorBackedLinkedList() { nodes_.push_back(Node{kAnchor, kAnchor, Traits::EmptyValue()}); }

  wtf_size_t size() const { return size_; }
  bool empty() const { return size_ == 0; }

  // 头/尾节点下标；空链表时返回 kAnchor。
  wtf_size_t Head() const { return nodes_[kAnchor].next; }
  wtf_size_t Tail() const { return nodes_[kAnchor].prev; }
  wtf_size_t Next(wtf_size_t index) const { return nodes_[index].next; }
  wtf_size_t Prev(wtf_size_t index) const { return nodes_[index].prev; }

  const T& ValueAt(wtf_size_t index) const {
    DCHECK_NE(index, kAnchor);
    return nodes_[index].value;
  }

  // 在 position 之前插入新节点，返回新节点下标。position == kAnchor 即追加到尾部。
  template <typename U>
  wtf_size_t InsertBefore(wtf_size_t position, U&& value) {
    wtf_size_t index;
    if (free_head_ != kNoFreeNode) {
      index = free_head_;
      free_head_ = nodes_[index].next;
      nodes_[index].value = std::forward<U>(value);
    } else {
      index = nodes_.size();
      // 先构造临时节点再 push_back：即便 value 引用了 nodes_ 内部，扩容也不会让它悬空。
      nodes_.push_back(Node{kAnchor, kAnchor, T(std::forward<U>(value))});
    }
    Link(position, index);
    ++size_;
    return index;
  }

  // 把已有节点 index 挪到 position 之前（O(1)，不拷贝值）。
  void MoveBefore(wtf_size_t position, wtf_size_t index) {
    DCHECK_NE(index, kAnchor);
    if (index == position)
      return;
    Unlink(index);
    Link(position, index);
  }

  void Erase(wtf_size_t index) {
    DCHECK_NE(index, kAnchor);
    Unlink(index);
    // 立即释放值持有的资源（如 scoped_refptr），节点本身进入空闲链表。
    nodes_[index].value = Traits::EmptyValue();
    nodes_[index].next = free_head_;
    free_head_ = index;
    --size_;
  }

  void clear() {
    nodes_.clear();
    nodes_.push_back(Node{kAnchor, kAnchor, Traits::EmptyValue()});
    free_head_ = kNoFreeNode;
    size_ = 0;
  }

  void swap(VectorBackedLinkedList& other) {
    std::swap(nodes_, other.nodes_);
    std::swap(free_head_, other.free_head_);
    std::swap(size_, other.size_);
  }

  // 已分配的节点数（含哨兵与空闲节点），用来验证空闲节点被复用。
  wtf_size_t NodeCountForTesting() const { return nodes_.size(); }

 private:
  struct Node {
    wtf_size_t prev;
    wtf_size_t next;
    T value;
  };

  void Link(wtf_size_t position, wtf_size_t index) {
    wtf_size_t prev = nodes_[position].prev;
    nodes_[index].prev = prev;
    nodes_[index].next = position;
    nodes_[prev].next = index;
    nodes_[position].prev = index;
  }

  void Unlink(wtf_size_t index) {
    Node& node = nodes_[index];
    nodes_[node.prev].next = node.next;
    nodes_[node.next].prev = node.prev;
  }

  Vector<Node> nodes_;
  wtf_size_t free_head_ = kNoFreeNode;
  wtf_size_t size_ = 0;
};

template <typename ValueArg, typename TraitsArg = HashTraits<ValueArg>>
class LinkedHashSet {
  using List = VectorBackedLinkedList<ValueArg, TraitsArg>;
  using Map = HashMap<ValueArg, wtf_size_t, TraitsArg>;

 public:
  using ValueType = ValueArg;
  using value_type = ValueArg;
  using ValuePeekInType = typename TraitsArg::PeekInType;

  // 双向迭代器：持有"链表指针 + 节点下标"。插入不会使其失效（下标稳定），
  // 只有删除它所指的元素才会。这一点比 HashSet 的迭代器宽松得多。
  class const_iterator {
   public:
    using iterator_category = std::bidirectional_iterator_tag;
    using value_type = ValueArg;
    using difference_type = std::ptrdiff_t;
    using pointer = const ValueArg*;
    using reference = const ValueArg&;

    const_iterator() = default;
    reference operator*() const { return list_->ValueAt(index_); }
    pointer operator->() const { return &list_->ValueAt(index_); }
    const_iterator& operator++() {
      index_ = list_->Next(index_);
      return *this;
    }
    const_iterator operator++(int) {
      const_iterator old = *this;
      ++*this;
      return old;
    }
    const_iterator& operator--() {
      index_ = list_->Prev(index_);
      return *this;
    }
    const_iterator operator--(int) {
      const_iterator old = *this;
      --*this;
      return old;
    }
    friend bool operator==(const const_iterator& a, const const_iterator& b) {
      return a.index_ == b.index_ && a.list_ == b.list_;
    }
    friend bool operator!=(const const_iterator& a, const const_iterator& b) { return !(a == b); }

   private:
    friend class LinkedHashSet;
    const_iterator(const List* list, wtf_size_t index) : list_(list), index_(index) {}

    const List* list_ = nullptr;
    wtf_size_t index_ = List::kAnchor;
  };
  using iterator = const_iterator;
  using const_reverse_iterator = std::reverse_iterator<const_iterator>;
  using reverse_iterator = const_reverse_iterator;

  struct AddResult {
    const ValueType* stored_value;
    bool is_new_entry;
  };

  LinkedHashSet() = default;
  LinkedHashSet(std::initializer_list<ValueType> list) {
    for (const ValueType& v : list)
      insert(v);
  }

  wtf_size_t size() const { return list_.size(); }
  bool empty() const { return list_.empty(); }
  bool IsEmpty() const { return empty(); }

  const_iterator begin() const { return const_iterator(&list_, list_.Head()); }
  const_iterator end() const { return const_iterator(&list_, List::kAnchor); }
  const_reverse_iterator rbegin() const { return const_reverse_iterator(end()); }
  const_reverse_iterator rend() const { return const_reverse_iterator(begin()); }

  const ValueType& front() const {
    DCHECK(!empty());
    return list_.ValueAt(list_.Head());
  }
  const ValueType& back() const {
    DCHECK(!empty());
    return list_.ValueAt(list_.Tail());
  }

  const_iterator find(ValuePeekInType value) const {
    auto it = map_.find(value);
    if (it == map_.end())
      return end();
    return const_iterator(&list_, it->value);
  }
  bool Contains(ValuePeekInType value) const { return map_.Contains(value); }

  // 不存在则追加到尾部；已存在则什么也不做（位置不变）。
  template <typename U>
  AddResult insert(U&& value) {
    return InsertOrMoveBefore(List::kAnchor, std::forward<U>(value), /*move_existing=*/false);
  }
  // 不存在则追加；已存在则挪到尾部（LRU 缓存的"最近使用"）。
  template <typename U>
  AddResult AppendOrMoveToLast(U&& value) {
    return InsertOrMoveBefore(List::kAnchor, std::forward<U>(value), /*move_existing=*/true);
  }
  // 不存在则插到头部；已存在则挪到头部。
  template <typename U>
  AddResult PrependOrMoveToFirst(U&& value) {
    return InsertOrMoveBefore(list_.Head(), std::forward<U>(value), /*move_existing=*/true);
  }
  // 插到 before 之前；已存在则位置不变（与 Blink 语义一致）。
  template <typename U>
  AddResult InsertBefore(const_iterator before, U&& value) {
    return InsertOrMoveBefore(before.index_, std::forward<U>(value), /*move_existing=*/false);
  }
  template <typename U>
  AddResult InsertBefore(ValuePeekInType before_value, U&& value) {
    return InsertBefore(find(before_value), std::forward<U>(value));
  }

  void erase(ValuePeekInType value) { EraseImpl<IdentityLookup>(value); }
  void erase(const_iterator it) {
    if (it == end())
      return;
    // *it 是 ValueType（如 scoped_refptr），不一定能转换为 PeekInType（如 const T*），
    // 所以用接受任意类型的翻译器查找。
    EraseImpl<ValueLookup>(*it);
  }

  void RemoveFirst() {
    DCHECK(!empty());
    erase(begin());
  }
  void pop_back() {
    DCHECK(!empty());
    erase(--end());
  }

  void clear() {
    map_.clear();
    list_.clear();
  }

  void swap(LinkedHashSet& other) {
    map_.swap(other.map_);
    list_.swap(other.list_);
  }

  wtf_size_t NodeCountForTesting() const { return list_.NodeCountForTesting(); }

 private:
  struct IdentityLookup {};
  struct ValueLookup {
    template <typename T>
    static unsigned GetHash(const T& key) { return TraitsArg::GetHash(key); }
    template <typename T, typename U>
    static bool Equal(const T& a, const U& b) { return TraitsArg::Equal(a, b); }
  };

  template <typename Lookup, typename T>
  void EraseImpl(const T& value) {
    auto it = [&] {
      if constexpr (std::is_same_v<Lookup, IdentityLookup>)
        return map_.find(value);
      else
        return map_.template Find<Lookup>(value);
    }();
    if (it == map_.end())
      return;
    wtf_size_t index = it->value;
    map_.erase(it);
    list_.Erase(index);  // value 可能引用这个节点，所以最后才删链表节点
  }

  template <typename U>
  AddResult InsertOrMoveBefore(wtf_size_t position, U&& value, bool move_existing) {
    // 一次哈希查找完成"判重 + 占位"：新键先以下标 0 占位，稍后回填真实下标。
    auto result = map_.insert(value, wtf_size_t{0});  // 以左值传入：拷贝一份进 map，原值留给链表
    if (!result.is_new_entry) {
      wtf_size_t index = result.stored_value->value;
      if (move_existing)
        list_.MoveBefore(position, index);
      return {&list_.ValueAt(index), false};
    }
    wtf_size_t index = list_.InsertBefore(position, std::forward<U>(value));
    result.stored_value->value = index;
    return {&list_.ValueAt(index), true};
  }

  Map map_;
  List list_;
};

}  // namespace WTF

using WTF::LinkedHashSet;

#endif  // WTF_LINKED_HASH_SET_H_
