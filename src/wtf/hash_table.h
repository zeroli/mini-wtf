// HashTable：WTF 所有哈希容器（HashSet/HashMap/HashCountedSet……）共用的开放寻址哈希表。
//
// 内存布局：一整块连续的桶数组，桶里直接存值。
//
//   std::unordered_set<int>          WTF::HashSet<int>
//   ┌───┬───┬───┬───┐               ┌───┬───┬───┬───┬───┬───┬───┬───┐
//   │ * │ * │ - │ * │ 桶=链表头      │ 0 │ 42│ 0 │ -1│ 7 │ 0 │ 0 │ 13│ 桶=值本身
//   └─┼─┴─┼─┴───┴─┼─┘               └───┴───┴───┴───┴───┴───┴───┴───┘
//     ▼   ▼       ▼                    0=空  -1=墓碑（由 HashTraits 定义）
//    节点 节点    节点（每个一次 malloc）
//
// 关键策略（与 Blink 一致）：
//  - 容量是 2 的幂，下标 = hash & (size - 1)；
//  - 冲突时用双重哈希探测：step = DoubleHash(hash) | 1；
//  - 装载因子（含墓碑）达到 1/2 就扩容；如果墓碑太多（有效元素 < 1/3），则"原地重哈希"清理墓碑；
//  - 删除时写墓碑，元素数降到 1/6 以下时缩容；
//  - 新表若 kEmptyValueIsZero 则直接 memset 0；
//  - 重哈希时，可 memcpy 重定位的类型直接按位搬运。
//
// 模板参数：
//   Key        键类型；
//   Value      桶中存放的值类型（HashSet 中就是 Key，HashMap 中是 KeyValuePair）；
//   Extractor  从 Value 中取出 Key；
//   Traits     Value 的特征（空值、墓碑构造、析构需求）；
//   KeyTraits  Key 的特征（哈希、相等、空值/墓碑判断）。
// 查找/插入还可以指定 Translator（HashTranslator），允许用"不同于 Key 的类型"查找，见 step 09。
#ifndef WTF_HASH_TABLE_H_
#define WTF_HASH_TABLE_H_

#include <cstring>
#include <iterator>
#include <new>
#include <utility>

#include "wtf/allocator/partitions.h"
#include "wtf/assertions.h"
#include "wtf/checked_numeric.h"
#include "wtf/hash_functions.h"
#include "wtf/hash_traits.h"
#include "wtf/math_extras.h"
#include "wtf/vector_traits.h"
#include "wtf/wtf_size_t.h"

namespace WTF {

template <typename ValueType>
struct HashTableAddResult {
  ValueType* stored_value;
  bool is_new_entry;
};

struct IdentityExtractor {
  template <typename T>
  static const T& Extract(const T& value) { return value; }
};

// 默认翻译器：查找键与存储键是同一种类型（或可直接交给 KeyTraits 比较的 PeekInType）。
template <typename KeyTraits, typename ValueTraits>
struct IdentityHashTranslator {
  template <typename T>
  static unsigned GetHash(const T& key) { return KeyTraits::GetHash(key); }
  template <typename T, typename U>
  static bool Equal(const T& a, const U& b) { return KeyTraits::Equal(a, b); }
  // location 是一个已初始化为空值的桶。
  template <typename T, typename U, typename V>
  static void Translate(T& location, U&&, V&& value) { location = std::forward<V>(value); }
};

template <typename Table, typename Value>
class HashTableIteratorBase;

template <typename Key, typename Value, typename Extractor, typename Traits,
          typename KeyTraits>
class HashTable {
 public:
  using KeyType = Key;
  using ValueType = Value;
  using ValueTraits = Traits;
  using KeyPeekInType = typename KeyTraits::PeekInType;
  using IdentityTranslatorType = IdentityHashTranslator<KeyTraits, Traits>;
  using AddResult = HashTableAddResult<ValueType>;
  using iterator = HashTableIteratorBase<HashTable, ValueType>;
  using const_iterator = HashTableIteratorBase<HashTable, const ValueType>;

  // 装载因子上限 1/kMaxLoad，下限 1/kMinLoad。
  static constexpr unsigned kMaxLoad = 2;
  static constexpr unsigned kMinLoad = 6;
  static constexpr unsigned kMinimumTableSize = KeyTraits::kMinimumTableSize;
  static_assert(IsPowerOfTwo(kMinimumTableSize), "");

  HashTable() = default;
  HashTable(const HashTable& other) { CopyFrom(other); }
  HashTable(HashTable&& other) noexcept { swap(other); }
  ~HashTable() {
    if (table_)
      DeleteAllBucketsAndDeallocate(table_, table_size_);
  }
  HashTable& operator=(const HashTable& other) {
    if (this != &other) {
      HashTable copy(other);
      swap(copy);
    }
    return *this;
  }
  HashTable& operator=(HashTable&& other) noexcept {
    HashTable moved(std::move(other));
    swap(moved);
    return *this;
  }

  void swap(HashTable& other) noexcept {
    std::swap(table_, other.table_);
    std::swap(table_size_, other.table_size_);
    std::swap(key_count_, other.key_count_);
    std::swap(deleted_count_, other.deleted_count_);
#if WTF_DCHECK_IS_ON
    // 交换后，两边已有的迭代器都失效。
    ++modifications_;
    ++other.modifications_;
#endif
  }

  iterator begin() { return iterator(this, table_, table_ + table_size_); }
  iterator end() { return iterator(this, table_ + table_size_, table_ + table_size_); }
  const_iterator begin() const { return const_iterator(this, table_, table_ + table_size_); }
  const_iterator end() const {
    return const_iterator(this, table_ + table_size_, table_ + table_size_);
  }

  wtf_size_t size() const { return key_count_; }
  wtf_size_t Capacity() const { return table_size_; }
  bool IsEmpty() const { return !key_count_; }
  wtf_size_t DeletedCountForTesting() const { return deleted_count_; }

  void ReserveCapacityForSize(wtf_size_t new_size) {
    wtf_size_t new_capacity = CalculateCapacity(new_size);
    if (new_capacity > table_size_)
      Rehash(new_capacity, nullptr);
  }

  // 插入：若已存在则返回已有元素（is_new_entry = false），不覆盖。
  template <typename IncomingValue>
  AddResult insert(IncomingValue&& value) {
    return insert<IdentityTranslatorType>(Extractor::Extract(value),
                                          std::forward<IncomingValue>(value));
  }

  // 用 Translator 插入：用 key 计算哈希、比较；若不存在，则 Translator::Translate(桶, key, extra)。
  template <typename Translator, typename T, typename Extra>
  AddResult insert(T&& key, Extra&& extra);

  template <typename Translator, typename T>
  ValueType* Lookup(const T& key) {
    return const_cast<ValueType*>(std::as_const(*this).template Lookup<Translator>(key));
  }
  template <typename Translator, typename T>
  const ValueType* Lookup(const T& key) const;

  iterator find(KeyPeekInType key) { return Find<IdentityTranslatorType>(key); }
  const_iterator find(KeyPeekInType key) const { return Find<IdentityTranslatorType>(key); }
  bool Contains(KeyPeekInType key) const { return Contains<IdentityTranslatorType>(key); }

  template <typename Translator, typename T>
  iterator Find(const T& key) {
    ValueType* entry = Lookup<Translator>(key);
    return entry ? MakeKnownGoodIterator(entry) : end();
  }
  template <typename Translator, typename T>
  const_iterator Find(const T& key) const {
    const ValueType* entry = Lookup<Translator>(key);
    return entry ? MakeKnownGoodIterator(entry) : end();
  }
  template <typename Translator, typename T>
  bool Contains(const T& key) const { return Lookup<Translator>(key); }

  void erase(KeyPeekInType key) { RemoveEntry(Lookup<IdentityTranslatorType>(key)); }
  void erase(iterator it) {
    if (it != end())
      RemoveEntry(it.position_);
  }
  void erase(const_iterator it) {
    if (it != end())
      RemoveEntry(const_cast<ValueType*>(it.position_));
  }
  // 按桶指针删除（不叫 erase，避免 HashSet<int>::erase(0) 与指针重载产生歧义）。
  void RemoveEntry(ValueType* pos) {
    if (!pos)
      return;
    RegisterModification();
    DeleteBucket(*pos);
    --key_count_;
    ++deleted_count_;
    if (ShouldShrink())
      Rehash(table_size_ / 2, nullptr);
  }

  void clear() {
    RegisterModification();
    if (!table_)
      return;
    DeleteAllBucketsAndDeallocate(table_, table_size_);
    table_ = nullptr;
    table_size_ = 0;
    key_count_ = 0;
    deleted_count_ = 0;
  }

  static bool IsEmptyBucket(const ValueType& value) {
    return IsHashTraitsEmptyValue<KeyTraits>(Extractor::Extract(value));
  }
  static bool IsDeletedBucket(const ValueType& value) {
    return KeyTraits::IsDeletedValue(Extractor::Extract(value));
  }
  static bool IsEmptyOrDeletedBucket(const ValueType& value) {
    return IsEmptyBucket(value) || IsDeletedBucket(value);
  }

  // 给定元素数，返回能容纳它且不触发扩容的最小容量：容量 > 2 * n。
  static wtf_size_t CalculateCapacity(wtf_size_t n) {
    CheckedNumeric<wtf_size_t> needed = n;
    needed *= kMaxLoad;
    needed += 1;
    wtf_size_t capacity = RoundUpToPowerOfTwo(needed.ValueOrDie());
    CHECK(capacity);  // 溢出时 RoundUpToPowerOfTwo 返回 0
    return std::max(capacity, kMinimumTableSize);
  }

 private:
  template <typename, typename>
  friend class HashTableIteratorBase;

  iterator MakeKnownGoodIterator(ValueType* pos) {
    return iterator(this, pos, table_ + table_size_, iterator::kKnownGood);
  }
  const_iterator MakeKnownGoodIterator(const ValueType* pos) const {
    return const_iterator(this, pos, table_ + table_size_, const_iterator::kKnownGood);
  }

  bool ShouldExpand() const { return (key_count_ + deleted_count_) * kMaxLoad >= table_size_; }
  // 有效元素不到 1/3：扩容是浪费，原地重哈希就能清掉墓碑、恢复探测效率。
  bool MustRehashInPlace() const { return key_count_ * kMinLoad < table_size_ * 2; }
  bool ShouldShrink() const {
    return key_count_ * kMinLoad < table_size_ && table_size_ > kMinimumTableSize;
  }

  ValueType* Expand(ValueType* entry_to_track) {
    wtf_size_t new_size;
    if (!table_size_)
      new_size = kMinimumTableSize;
    else if (MustRehashInPlace())
      new_size = table_size_;
    else
      new_size = table_size_ * 2;
    return Rehash(new_size, entry_to_track);
  }

  static ValueType* AllocateTable(wtf_size_t size) {
    CheckedNumeric<size_t> bytes = size;
    bytes *= sizeof(ValueType);
    auto* table =
        static_cast<ValueType*>(Partitions::BufferMalloc(bytes.ValueOrDie(), "HashTable"));
    if constexpr (Traits::kEmptyValueIsZero) {
      // 空值就是全 0：一次 memset 完成初始化。
      std::memset(static_cast<void*>(table), 0, bytes.ValueOrDie());
    } else {
      for (wtf_size_t i = 0; i < size; ++i)
        InitializeBucket(table[i]);
    }
    return table;
  }

  static void InitializeBucket(ValueType& bucket) { new (&bucket) ValueType(Traits::EmptyValue()); }

  static void DeleteBucket(ValueType& bucket) {
    if constexpr (Traits::kNeedsDestruction)
      bucket.~ValueType();
    Traits::ConstructDeletedValue(bucket);
  }

  // 墓碑桶不析构（墓碑不是合法对象）；空桶与正常桶都要析构。
  static void DeleteAllBucketsAndDeallocate(ValueType* table, wtf_size_t size) {
    if constexpr (Traits::kNeedsDestruction) {
      for (wtf_size_t i = 0; i < size; ++i) {
        if (!IsDeletedBucket(table[i]))
          table[i].~ValueType();
      }
    }
    Partitions::BufferFree(table);
  }

  // 在（不含墓碑的）新表中为 key 找到空桶。新表中不会有相等的键，所以无需比较。
  ValueType* LookupForReinsert(const KeyType& key) {
    wtf_size_t size_mask = table_size_ - 1;
    unsigned h = KeyTraits::GetHash(key);
    wtf_size_t i = h & size_mask;
    unsigned probe = 0;
    while (!IsEmptyBucket(table_[i])) {
      if (!probe)
        probe = DoubleHash(h) | 1;
      i = (i + probe) & size_mask;
    }
    return table_ + i;
  }

  ValueType* Rehash(wtf_size_t new_size, ValueType* entry_to_track);
  void CopyFrom(const HashTable& other);

  template <typename Translator, typename T>
  void CheckKey(const T& key) const;

  void RegisterModification() {
#if WTF_DCHECK_IS_ON
    ++modifications_;
#endif
  }

  ValueType* table_ = nullptr;
  wtf_size_t table_size_ = 0;
  wtf_size_t key_count_ = 0;
  wtf_size_t deleted_count_ = 0;
#if WTF_DCHECK_IS_ON
  // 修改计数：迭代器记录创建时的值，使用时比对，及早发现"边迭代边修改"。
  uint64_t modifications_ = 0;
#endif
};

// ---------------------------------------------------------------------------
// 迭代器：顺序扫描桶数组，跳过空桶和墓碑。
// ---------------------------------------------------------------------------
template <typename Table, typename Value>
class HashTableIteratorBase {
  using MutableValue = std::remove_const_t<Value>;

 public:
  using iterator_category = std::forward_iterator_tag;
  using value_type = MutableValue;
  using difference_type = ptrdiff_t;
  using pointer = Value*;
  using reference = Value&;

  enum KnownGoodTag { kKnownGood };

  HashTableIteratorBase() = default;
  HashTableIteratorBase(const Table* container, Value* position, Value* end)
      : position_(position), end_(end) {
    InitModifications(container);
    SkipEmptyBuckets();
  }
  HashTableIteratorBase(const Table* container, Value* position, Value* end, KnownGoodTag)
      : position_(position), end_(end) {
    InitModifications(container);
  }
  // iterator → const_iterator。
  template <typename V, typename = std::enable_if_t<std::is_same_v<const V, Value> &&
                                                    !std::is_same_v<V, Value>>>
  HashTableIteratorBase(const HashTableIteratorBase<Table, V>& other)  // NOLINT
      : position_(other.position_), end_(other.end_) {
#if WTF_DCHECK_IS_ON
    container_ = other.container_;
    container_modifications_ = other.container_modifications_;
#endif
  }

  reference operator*() const {
    CheckModifications();
    return *position_;
  }
  pointer operator->() const { return &**this; }
  pointer get() const { return &**this; }

  HashTableIteratorBase& operator++() {
    CheckModifications();
    DCHECK(position_ != end_);
    ++position_;
    SkipEmptyBuckets();
    return *this;
  }
  HashTableIteratorBase operator++(int) {
    auto tmp = *this;
    ++*this;
    return tmp;
  }

  friend bool operator==(const HashTableIteratorBase& a, const HashTableIteratorBase& b) {
    return a.position_ == b.position_;
  }
  friend bool operator!=(const HashTableIteratorBase& a, const HashTableIteratorBase& b) {
    return a.position_ != b.position_;
  }

 private:
  template <typename, typename, typename, typename, typename>
  friend class HashTable;
  template <typename, typename>
  friend class HashTableIteratorBase;

  void SkipEmptyBuckets() {
    while (position_ != end_ && Table::IsEmptyOrDeletedBucket(*position_))
      ++position_;
  }

  void InitModifications(const Table* container) {
#if WTF_DCHECK_IS_ON
    container_ = container;
    container_modifications_ = container->modifications_;
#endif
  }
  void CheckModifications() const {
#if WTF_DCHECK_IS_ON
    // 容器在迭代器创建后被修改过（插入/删除/重哈希）：迭代器可能指向已释放的旧表。
    DCHECK(container_->modifications_ == container_modifications_);
#endif
  }

  Value* position_ = nullptr;
  Value* end_ = nullptr;
#if WTF_DCHECK_IS_ON
  const Table* container_ = nullptr;
  uint64_t container_modifications_ = 0;
#endif
};

// ---------------------------------------------------------------------------
// 实现
// ---------------------------------------------------------------------------
template <typename Key, typename Value, typename Extractor, typename Traits, typename KeyTraits>
template <typename Translator, typename T>
void HashTable<Key, Value, Extractor, Traits, KeyTraits>::CheckKey(const T& key) const {
#if WTF_DCHECK_IS_ON
  // 用空值或墓碑作为键是逻辑错误：插入后会"看不见"，计数却增加了。
  if constexpr (KeyTraits::kSafeToCompareToEmptyOrDeleted) {
    DCHECK(!Translator::Equal(KeyTraits::EmptyValue(), key));
    alignas(KeyType) unsigned char storage[sizeof(KeyType)];
    KeyType& deleted = *reinterpret_cast<KeyType*>(storage);
    KeyTraits::ConstructDeletedValue(deleted);
    DCHECK(!Translator::Equal(deleted, key));
  }
#endif
}

template <typename Key, typename Value, typename Extractor, typename Traits, typename KeyTraits>
template <typename Translator, typename T>
auto HashTable<Key, Value, Extractor, Traits, KeyTraits>::Lookup(const T& key) const
    -> const ValueType* {
  CheckKey<Translator>(key);
  if (!table_)
    return nullptr;
  wtf_size_t size_mask = table_size_ - 1;
  unsigned h = Translator::GetHash(key);
  wtf_size_t i = h & size_mask;
  unsigned probe = 0;
  while (true) {
    const ValueType* entry = table_ + i;
    if (IsEmptyBucket(*entry))
      return nullptr;  // 遇到空桶：键一定不存在
    if (!IsDeletedBucket(*entry) && Translator::Equal(Extractor::Extract(*entry), key))
      return entry;
    // 墓碑或不相等：继续沿着双重哈希序列探测。
    if (!probe)
      probe = DoubleHash(h) | 1;
    i = (i + probe) & size_mask;
  }
}

template <typename Key, typename Value, typename Extractor, typename Traits, typename KeyTraits>
template <typename Translator, typename T, typename Extra>
auto HashTable<Key, Value, Extractor, Traits, KeyTraits>::insert(T&& key, Extra&& extra)
    -> AddResult {
  CheckKey<Translator>(key);
  if (!table_)
    Expand(nullptr);

  wtf_size_t size_mask = table_size_ - 1;
  unsigned h = Translator::GetHash(key);
  wtf_size_t i = h & size_mask;
  unsigned probe = 0;
  ValueType* deleted_entry = nullptr;
  ValueType* entry;
  while (true) {
    entry = table_ + i;
    if (IsEmptyBucket(*entry))
      break;
    if (IsDeletedBucket(*entry)) {
      // 记住第一个墓碑：键若不存在，就复用它（但必须探测到空桶才能确认不存在）。
      if (!deleted_entry)
        deleted_entry = entry;
    } else if (Translator::Equal(Extractor::Extract(*entry), key)) {
      return AddResult{entry, false};
    }
    if (!probe)
      probe = DoubleHash(h) | 1;
    i = (i + probe) & size_mask;
  }

  RegisterModification();
  if (deleted_entry) {
    InitializeBucket(*deleted_entry);  // 墓碑不是合法对象，先恢复成空值
    entry = deleted_entry;
    --deleted_count_;
  }
  Translator::Translate(*entry, std::forward<T>(key), std::forward<Extra>(extra));
  ++key_count_;
  if (ShouldExpand())
    entry = Expand(entry);
  return AddResult{entry, true};
}

template <typename Key, typename Value, typename Extractor, typename Traits, typename KeyTraits>
auto HashTable<Key, Value, Extractor, Traits, KeyTraits>::Rehash(wtf_size_t new_size,
                                                                ValueType* entry_to_track)
    -> ValueType* {
  RegisterModification();
  ValueType* old_table = table_;
  wtf_size_t old_size = table_size_;
  table_ = AllocateTable(new_size);
  table_size_ = new_size;

  ValueType* new_entry = nullptr;
  for (wtf_size_t i = 0; i < old_size; ++i) {
    ValueType& bucket = old_table[i];
    if (IsEmptyOrDeletedBucket(bucket))
      continue;
    ValueType* dst = LookupForReinsert(Extractor::Extract(bucket));
    if constexpr (VectorTraits<ValueType>::kCanMoveWithMemcpy) {
      // 可重定位：按位搬运，旧桶随后直接丢弃，不析构。
      std::memcpy(static_cast<void*>(dst), static_cast<const void*>(&bucket), sizeof(ValueType));
    } else {
      if constexpr (Traits::kNeedsDestruction)
        dst->~ValueType();
      new (dst) ValueType(std::move(bucket));
    }
    if (&bucket == entry_to_track)
      new_entry = dst;
  }
  deleted_count_ = 0;

  if (old_table) {
    if constexpr (VectorTraits<ValueType>::kCanMoveWithMemcpy) {
      // 约定：可重定位类型的空值不持有资源，旧表直接释放即可。
      Partitions::BufferFree(old_table);
    } else {
      DeleteAllBucketsAndDeallocate(old_table, old_size);
    }
  }
  return new_entry;
}

template <typename Key, typename Value, typename Extractor, typename Traits, typename KeyTraits>
void HashTable<Key, Value, Extractor, Traits, KeyTraits>::CopyFrom(const HashTable& other) {
  if (!other.key_count_)
    return;
  table_size_ = CalculateCapacity(other.key_count_);
  table_ = AllocateTable(table_size_);
  for (const ValueType& bucket : other) {
    ValueType* dst = LookupForReinsert(Extractor::Extract(bucket));
    if constexpr (VectorTraits<ValueType>::kCanCopyWithMemcpy) {
      std::memcpy(static_cast<void*>(dst), static_cast<const void*>(&bucket), sizeof(ValueType));
    } else {
      if constexpr (Traits::kNeedsDestruction)
        dst->~ValueType();
      new (dst) ValueType(bucket);
    }
  }
  key_count_ = other.key_count_;
}

}  // namespace WTF

#endif  // WTF_HASH_TABLE_H_
