// WTF::HashCountedSet<T>：多重集合（multiset），记录每个元素出现的次数。
//
// 实现就是 HashMap<T, unsigned>：同一元素只占一个桶，计数存在 value 里。
// 对比 std::unordered_multiset：后者每次插入都新增一个节点，重复元素越多越浪费。
// Blink 用它统计诸如"每种 CSS 属性被使用的次数"、"某个对象被多少观察者引用"等。
#ifndef WTF_HASH_COUNTED_SET_H_
#define WTF_HASH_COUNTED_SET_H_

#include "wtf/hash_map.h"

namespace WTF {

template <typename Value, typename Traits = HashTraits<Value>>
class HashCountedSet {
  using ImplType = HashMap<Value, unsigned, Traits>;

 public:
  using ValueType = Value;
  using ValuePeekInType = typename Traits::PeekInType;
  using iterator = typename ImplType::const_iterator;
  using const_iterator = typename ImplType::const_iterator;
  using AddResult = typename ImplType::AddResult;

  wtf_size_t size() const { return impl_.size(); }  // 不同元素的个数
  bool empty() const { return impl_.empty(); }
  bool IsEmpty() const { return impl_.IsEmpty(); }
  wtf_size_t Capacity() const { return impl_.Capacity(); }

  iterator begin() const { return impl_.begin(); }
  iterator end() const { return impl_.end(); }

  iterator find(ValuePeekInType value) const { return impl_.find(value); }
  bool Contains(ValuePeekInType value) const { return impl_.Contains(value); }
  unsigned count(ValuePeekInType value) const { return impl_.at(value); }

  // 计数增加 count；返回的 is_new_entry 表示该元素此前是否不存在。
  template <typename V>
  AddResult insert(V&& value, unsigned count = 1) {
    DCHECK_GT(count, 0u);
    AddResult result = impl_.insert(std::forward<V>(value), 0u);
    result.stored_value->value += count;
    return result;
  }

  // 计数减一；减到 0 时删除元素并返回 true。
  bool erase(ValuePeekInType value) { return erase(impl_.find(value)); }
  bool erase(iterator it) {
    if (it == end())
      return false;
    unsigned old = it->value;
    DCHECK_GT(old, 0u);
    if (old > 1) {
      // 迭代器是 const 的；元素仍在原位，通过 const_cast 修改计数不会影响哈希表结构。
      const_cast<unsigned&>(it->value) = old - 1;
      return false;
    }
    impl_.erase(it);
    return true;
  }

  // 无论计数多少，整个删除。
  void RemoveAll(ValuePeekInType value) { impl_.erase(value); }
  void clear() { impl_.clear(); }

 private:
  ImplType impl_;
};

}  // namespace WTF

using WTF::HashCountedSet;

#endif  // WTF_HASH_COUNTED_SET_H_
