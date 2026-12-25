// KeyValuePair<K, V>：HashMap 桶中存放的元素。
//
// 与 std::pair 不同，成员名是 key / value，读起来更清楚：
//   for (const auto& entry : map) use(entry.key, entry.value);
// 并且（与 Blink 一致）key 不是 const：HashTable 需要在桶里原地构造/重写墓碑。
// 使用者不应修改迭代中的 key——那会破坏哈希表结构。
#ifndef WTF_KEY_VALUE_PAIR_H_
#define WTF_KEY_VALUE_PAIR_H_

#include <new>
#include <utility>

#include "wtf/hash_traits.h"
#include "wtf/vector_traits.h"

namespace WTF {

template <typename KeyTypeArg, typename ValueTypeArg>
struct KeyValuePair {
  using KeyType = KeyTypeArg;
  using ValueType = ValueTypeArg;

  KeyValuePair() = default;
  template <typename K, typename V>
  KeyValuePair(K&& k, V&& v) : key(std::forward<K>(k)), value(std::forward<V>(v)) {}

  KeyType key;
  ValueType value;
};

// 桶的空值/墓碑只看 key；value 只需要能构造出"空"状态。
template <typename KeyTraitsArg, typename ValueTraitsArg>
struct KeyValuePairHashTraits
    : GenericHashTraitsBase<KeyValuePair<typename KeyTraitsArg::TraitType,
                                         typename ValueTraitsArg::TraitType>> {
  using KeyTraits = KeyTraitsArg;
  using ValueTraits = ValueTraitsArg;
  using TraitType =
      KeyValuePair<typename KeyTraits::TraitType, typename ValueTraits::TraitType>;

  static constexpr bool kEmptyValueIsZero =
      KeyTraits::kEmptyValueIsZero && ValueTraits::kEmptyValueIsZero;
  static constexpr bool kNeedsDestruction =
      KeyTraits::kNeedsDestruction || ValueTraits::kNeedsDestruction;
  static constexpr unsigned kMinimumTableSize = KeyTraits::kMinimumTableSize;

  static TraitType EmptyValue() {
    return TraitType(KeyTraits::EmptyValue(), ValueTraits::EmptyValue());
  }
  static bool IsEmptyValue(const TraitType& v) { return KeyTraits::IsEmptyValue(v.key); }
  static void ConstructDeletedValue(TraitType& slot) {
    KeyTraits::ConstructDeletedValue(slot.key);
    // 墓碑桶整体不会被析构，value 置为空值即可（空值不持有资源）。
    new (&slot.value) typename ValueTraits::TraitType(ValueTraits::EmptyValue());
  }
  static bool IsDeletedValue(const TraitType& v) { return KeyTraits::IsDeletedValue(v.key); }
};

struct KeyValuePairExtractor {
  template <typename T>
  static const typename T::KeyType& Extract(const T& p) { return p.key; }
};

// 能力 = 两个成员能力的"与"，使 HashMap<int, scoped_refptr<T>> 等在重哈希时整体 memcpy。
template <typename K, typename V>
struct VectorTraits<KeyValuePair<K, V>> {
  using A = VectorTraits<K>;
  using B = VectorTraits<V>;
  static constexpr bool kNeedsDestruction = A::kNeedsDestruction || B::kNeedsDestruction;
  static constexpr bool kCanInitializeWithMemset =
      A::kCanInitializeWithMemset && B::kCanInitializeWithMemset;
  static constexpr bool kCanMoveWithMemcpy = A::kCanMoveWithMemcpy && B::kCanMoveWithMemcpy;
  static constexpr bool kCanCopyWithMemcpy = A::kCanCopyWithMemcpy && B::kCanCopyWithMemcpy;
  static constexpr bool kCanFillWithMemset = false;
  static constexpr bool kCanCompareWithMemcmp = false;
};

}  // namespace WTF

using WTF::KeyValuePair;

#endif  // WTF_KEY_VALUE_PAIR_H_
