// WTF::HashMap<K, V>：基于开放寻址 HashTable 的映射。
//
// 桶里直接存 KeyValuePair<K, V>，与 HashSet 共用同一份 HashTable 实现：
//   HashTable<K, KeyValuePair<K,V>, KeyValuePairExtractor, KeyValuePairHashTraits, KeyTraits>
//
// 与 std::unordered_map 的 API 差异（与 Blink 一致）：
//   insert(k, v)   只在键不存在时插入，已存在则什么也不改，返回 AddResult；
//   Set(k, v)      插入或覆盖；
//   at(k)          返回值的拷贝，不存在时返回值类型的"空值"（不会像 operator[] 那样偷偷插入）；
//   Take(k)        取出值并删除条目；
//   Keys()/Values()只遍历键或值的视图。
// 另外支持 HashTranslator 异构查找：Find<Translator>(任意类型)。
#ifndef WTF_HASH_MAP_H_
#define WTF_HASH_MAP_H_

#include <initializer_list>
#include <utility>

#include "wtf/hash_table.h"
#include "wtf/key_value_pair.h"

namespace WTF {

// 用户 Translator 需提供：
//   static unsigned GetHash(const T& key);
//   static bool Equal(const KeyType& stored, const T& key);
//   static void Translate(KeyType& location, T&& key);   // 仅插入时需要：把 key 转换成真正的 KeyType
// 适配器负责把它接入 HashTable 的三参数 Translate 接口，并顺带写入 value。
template <typename Translator>
struct HashMapTranslatorAdapter {
  template <typename T>
  static unsigned GetHash(const T& key) { return Translator::GetHash(key); }
  template <typename T, typename U>
  static bool Equal(const T& a, const U& b) { return Translator::Equal(a, b); }
  template <typename Pair, typename T, typename V>
  static void Translate(Pair& location, T&& key, V&& mapped) {
    Translator::Translate(location.key, std::forward<T>(key));
    location.value = std::forward<V>(mapped);
  }
};

// 默认插入翻译器：key 与 value 分开传入，直接赋值进桶，避免先构造一个临时 KeyValuePair。
template <typename KeyTraits>
struct HashMapIdentityTranslator {
  template <typename T>
  static unsigned GetHash(const T& key) { return KeyTraits::GetHash(key); }
  template <typename T, typename U>
  static bool Equal(const T& a, const U& b) { return KeyTraits::Equal(a, b); }
  template <typename Pair, typename T, typename V>
  static void Translate(Pair& location, T&& key, V&& mapped) {
    location.key = std::forward<T>(key);
    location.value = std::forward<V>(mapped);
  }
};

template <typename KeyArg, typename MappedArg, typename KeyTraitsArg = HashTraits<KeyArg>,
          typename MappedTraitsArg = HashTraits<MappedArg>>
class HashMap {
 public:
  using KeyType = KeyArg;
  using MappedType = MappedArg;
  using KeyTraits = KeyTraitsArg;
  using MappedTraits = MappedTraitsArg;
  using ValueType = KeyValuePair<KeyType, MappedType>;
  using ValueTraits = KeyValuePairHashTraits<KeyTraits, MappedTraits>;
  using KeyPeekInType = typename KeyTraits::PeekInType;

 private:
  using HashTableType =
      HashTable<KeyType, ValueType, KeyValuePairExtractor, ValueTraits, KeyTraits>;
  using IdentityTranslator = HashMapIdentityTranslator<KeyTraits>;

 public:
  using iterator = typename HashTableType::iterator;
  using const_iterator = typename HashTableType::const_iterator;
  using AddResult = typename HashTableType::AddResult;

  HashMap() = default;
  HashMap(std::initializer_list<ValueType> list) {
    ReserveCapacityForSize(static_cast<wtf_size_t>(list.size()));
    for (const ValueType& kv : list)
      insert(kv.key, kv.value);
  }

  wtf_size_t size() const { return impl_.size(); }
  wtf_size_t Capacity() const { return impl_.Capacity(); }
  bool empty() const { return impl_.IsEmpty(); }
  bool IsEmpty() const { return impl_.IsEmpty(); }
  void ReserveCapacityForSize(wtf_size_t size) { impl_.ReserveCapacityForSize(size); }

  iterator begin() { return impl_.begin(); }
  iterator end() { return impl_.end(); }
  const_iterator begin() const { return impl_.begin(); }
  const_iterator end() const { return impl_.end(); }

  iterator find(KeyPeekInType key) { return impl_.template Find<IdentityTranslator>(key); }
  const_iterator find(KeyPeekInType key) const {
    return impl_.template Find<IdentityTranslator>(key);
  }
  bool Contains(KeyPeekInType key) const {
    return impl_.template Contains<IdentityTranslator>(key);
  }

  // 返回值的拷贝；键不存在时返回 MappedTraits::EmptyValue()。
  MappedType at(KeyPeekInType key) const {
    const ValueType* entry = impl_.template Lookup<IdentityTranslator>(key);
    return entry ? entry->value : MappedTraits::EmptyValue();
  }

  // 仅当键不存在时插入。
  template <typename K, typename V>
  AddResult insert(K&& key, V&& mapped) {
    return impl_.template insert<IdentityTranslator>(std::forward<K>(key),
                                                     std::forward<V>(mapped));
  }

  // 插入或覆盖。
  template <typename K, typename V>
  AddResult Set(K&& key, V&& mapped) {
    AddResult result = insert(std::forward<K>(key), std::forward<V>(mapped));
    if (!result.is_new_entry) {
      // 键已存在：std::forward 的 mapped 并未被消费（Translate 没有执行），可以安全地再用一次。
      result.stored_value->value = std::forward<V>(mapped);
    }
    return result;
  }

  void erase(KeyPeekInType key) { impl_.erase(key); }
  void erase(iterator it) { impl_.erase(it); }
  void erase(const_iterator it) { impl_.erase(it); }
  void clear() { impl_.clear(); }

  MappedType Take(KeyPeekInType key) {
    ValueType* entry = impl_.template Lookup<IdentityTranslator>(key);
    if (!entry)
      return MappedTraits::EmptyValue();
    MappedType result = std::move(entry->value);
    impl_.RemoveEntry(entry);
    return result;
  }

  // ---- HashTranslator 异构查找/插入 ----
  template <typename Translator, typename T>
  iterator Find(const T& key) {
    return impl_.template Find<HashMapTranslatorAdapter<Translator>>(key);
  }
  template <typename Translator, typename T>
  const_iterator Find(const T& key) const {
    return impl_.template Find<HashMapTranslatorAdapter<Translator>>(key);
  }
  template <typename Translator, typename T>
  bool Contains(const T& key) const {
    return impl_.template Contains<HashMapTranslatorAdapter<Translator>>(key);
  }
  // 只有在键不存在时才调用 Translator::Translate 构造真正的 KeyType。
  template <typename Translator, typename T, typename V>
  AddResult Insert(T&& key, V&& mapped) {
    return impl_.template insert<HashMapTranslatorAdapter<Translator>>(
        std::forward<T>(key), std::forward<V>(mapped));
  }

  void swap(HashMap& other) { impl_.swap(other.impl_); }

  // ---- Keys() / Values() 视图 ----
  template <typename MapIterator, bool kIsKeys>
  class ProjectionIterator {
   public:
    explicit ProjectionIterator(MapIterator it) : it_(it) {}
    decltype(auto) operator*() const {
      if constexpr (kIsKeys)
        return (it_->key);
      else
        return (it_->value);
    }
    auto operator->() const { return &**this; }
    ProjectionIterator& operator++() {
      ++it_;
      return *this;
    }
    bool operator==(const ProjectionIterator& o) const { return it_ == o.it_; }
    bool operator!=(const ProjectionIterator& o) const { return it_ != o.it_; }

   private:
    MapIterator it_;
  };

  template <typename Iter>
  struct Range {
    Iter b, e;
    Iter begin() const { return b; }
    Iter end() const { return e; }
  };

  auto Keys() const {
    using It = ProjectionIterator<const_iterator, true>;
    return Range<It>{It(begin()), It(end())};
  }
  auto Values() {
    using It = ProjectionIterator<iterator, false>;
    return Range<It>{It(begin()), It(end())};
  }
  auto Values() const {
    using It = ProjectionIterator<const_iterator, false>;
    return Range<It>{It(begin()), It(end())};
  }

 private:
  HashTableType impl_;
};

template <typename K, typename V, typename KT, typename VT>
bool operator==(const HashMap<K, V, KT, VT>& a, const HashMap<K, V, KT, VT>& b) {
  if (a.size() != b.size())
    return false;
  for (const auto& entry : a) {
    auto it = b.find(entry.key);
    if (it == b.end() || !(it->value == entry.value))
      return false;
  }
  return true;
}
template <typename K, typename V, typename KT, typename VT>
bool operator!=(const HashMap<K, V, KT, VT>& a, const HashMap<K, V, KT, VT>& b) {
  return !(a == b);
}

}  // namespace WTF

using WTF::HashMap;

#endif  // WTF_HASH_MAP_H_
