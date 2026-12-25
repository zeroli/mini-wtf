// WTF::HashSet<T, Traits>：基于开放寻址 HashTable 的集合。
//
// 用法与 std::unordered_set 相近，但：
//  - insert 返回 AddResult{stored_value, is_new_entry}；
//  - 迭代器总是 const：修改元素会改变其哈希，破坏表结构；
//  - 键不能等于 Traits 的空值/墓碑（HashSet<int> 不能放 0 和 -1，DCHECK 会报错）；
//  - 查找参数是 PeekInType：HashSet<scoped_refptr<T>> 可直接用 T* 查找。
#ifndef WTF_HASH_SET_H_
#define WTF_HASH_SET_H_

#include <initializer_list>
#include <utility>

#include "wtf/hash_table.h"

namespace WTF {

template <typename ValueArg, typename TraitsArg = HashTraits<ValueArg>>
class HashSet {
  using HashTableType = HashTable<ValueArg, ValueArg, IdentityExtractor, TraitsArg, TraitsArg>;

 public:
  using ValueType = ValueArg;
  using value_type = ValueArg;
  using ValueTraits = TraitsArg;
  using ValuePeekInType = typename TraitsArg::PeekInType;
  using iterator = typename HashTableType::const_iterator;
  using const_iterator = typename HashTableType::const_iterator;
  using AddResult = typename HashTableType::AddResult;

  HashSet() = default;
  HashSet(std::initializer_list<ValueType> list) {
    ReserveCapacityForSize(static_cast<wtf_size_t>(list.size()));
    for (const ValueType& v : list)
      insert(v);
  }

  wtf_size_t size() const { return impl_.size(); }
  wtf_size_t Capacity() const { return impl_.Capacity(); }
  bool empty() const { return impl_.IsEmpty(); }
  bool IsEmpty() const { return impl_.IsEmpty(); }
  wtf_size_t DeletedCountForTesting() const { return impl_.DeletedCountForTesting(); }

  void ReserveCapacityForSize(wtf_size_t size) { impl_.ReserveCapacityForSize(size); }

  iterator begin() const { return impl_.begin(); }
  iterator end() const { return impl_.end(); }

  iterator find(ValuePeekInType value) const { return impl_.find(value); }
  bool Contains(ValuePeekInType value) const { return impl_.Contains(value); }

  template <typename IncomingValue>
  AddResult insert(IncomingValue&& value) {
    return impl_.insert(std::forward<IncomingValue>(value));
  }

  void erase(ValuePeekInType value) { impl_.erase(value); }
  void erase(iterator it) { impl_.erase(it); }
  void clear() { impl_.clear(); }

  // 取出元素（转移所有权，对 unique_ptr / scoped_refptr 很有用）；不存在时返回空值。
  ValueType Take(ValuePeekInType value) {
    ValueType* entry = impl_.template Lookup<typename HashTableType::IdentityTranslatorType>(value);
    if (!entry)
      return ValueTraits::EmptyValue();
    ValueType result = std::move(*entry);
    impl_.RemoveEntry(entry);
    return result;
  }

  void swap(HashSet& other) { impl_.swap(other.impl_); }

  friend bool operator==(const HashSet& a, const HashSet& b) {
    if (a.size() != b.size())
      return false;
    for (const ValueType& v : a) {
      if (!b.Contains(v))
        return false;
    }
    return true;
  }
  friend bool operator!=(const HashSet& a, const HashSet& b) { return !(a == b); }

 private:
  HashTableType impl_;
};

}  // namespace WTF

using WTF::HashSet;

#endif  // WTF_HASH_SET_H_
