// HashTraits<T>：告诉哈希表"如何对待 T"。
//
// 开放寻址哈希表的每个桶都直接存放值本身（不像 std::unordered_map 那样存节点指针），
// 因此桶有三种状态，必须能从值本身区分出来：
//   空（empty）    ：从未使用过。查找遇到空桶即可停止。
//   已删除（deleted）：曾经有值、后来被删除的"墓碑"。查找要跳过它继续探测，插入可以复用它。
//   正常值
// 所以每种键类型都要挑出两个"不可能是真实键"的特殊值，这就是 HashTraits 的核心职责：
//
//   static unsigned GetHash(const T&);                 // 哈希
//   static bool Equal(const T&, const T&);             // 相等
//   static T EmptyValue();  static bool IsEmptyValue(const T&);
//   static void ConstructDeletedValue(T& slot);  static bool IsDeletedValue(const T&);
//   static constexpr bool kEmptyValueIsZero;           // 空值全 0 → 新表可直接 memset/零页
//   static constexpr bool kNeedsDestruction;           // 删除/销毁时是否需调用析构
//   static constexpr bool kSafeToCompareToEmptyOrDeleted;  // Equal(key, 空/墓碑) 是否安全
//   static constexpr unsigned kMinimumTableSize;
//   using PeekInType;                                  // 查找时接受的参数类型
//
// 新版 Blink 把原来独立的 HashFunctions（DefaultHash<T>）合并进了 HashTraits，
// 容器只需要一个模板参数：HashSet<T, Traits = HashTraits<T>>。本项目采用这一设计。
//
// 代价：特殊值不能作为真实键插入。比如 HashSet<int> 不能存 0 和 -1，
// 需要的话改用 IntWithZeroKeyHashTraits（把 max 与 max-1 作为特殊值）。
#ifndef WTF_HASH_TRAITS_H_
#define WTF_HASH_TRAITS_H_

#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

#include "wtf/hash_functions.h"
#include "wtf/hash_table_deleted_value_type.h"
#include "wtf/ref_counted.h"

namespace WTF {

// 主模板见下方 GenericHashTraits：提供 EmptyValue() = T() 等通用能力，
// 足以作为 HashMap 的"值"类型；但没有 GetHash/墓碑，作为键使用时会编译失败，
// 提醒使用者为自定义键类型特化 HashTraits。
template <typename T, typename Enable = void>
struct HashTraits;

template <typename T>
struct GenericHashTraitsBase {
  using TraitType = T;
  using PeekInType = const T&;

  static constexpr bool kEmptyValueIsZero = false;
  static constexpr bool kNeedsDestruction = !std::is_trivially_destructible_v<T>;
  static constexpr bool kSafeToCompareToEmptyOrDeleted = true;
  // 最小表容量（桶数），必须是 2 的幂。
  static constexpr unsigned kMinimumTableSize = 8;

  static bool Equal(const T& a, const T& b) { return a == b; }
};

template <typename T>
struct GenericHashTraits : GenericHashTraitsBase<T> {
  static T EmptyValue() { return T(); }
  static bool IsEmptyValue(const T& value) { return value == EmptyValue(); }
};

template <typename T, typename Enable>
struct HashTraits : GenericHashTraits<T> {};

// ---------------------------------------------------------------------------
// 整数：空 = 0，墓碑 = -1（无符号即 max）。
// ---------------------------------------------------------------------------
template <typename T>
struct IntHashTraits : GenericHashTraitsBase<T> {
  static_assert(std::is_integral_v<T>, "");
  static constexpr bool kEmptyValueIsZero = true;

  static unsigned GetHash(T key) { return HashIntegral(key); }
  static constexpr T EmptyValue() { return 0; }
  static bool IsEmptyValue(T value) { return value == EmptyValue(); }
  static constexpr T DeletedValue() { return static_cast<T>(-1); }
  static void ConstructDeletedValue(T& slot) { slot = DeletedValue(); }
  static bool IsDeletedValue(T value) { return value == DeletedValue(); }
};

// 需要把 0 当作真实键时：空 = max，墓碑 = max - 1。
// 代价是空值不再全 0，新表必须逐个桶写入空值，而不能直接 memset。
template <typename T>
struct IntWithZeroKeyHashTraits : IntHashTraits<T> {
  static constexpr bool kEmptyValueIsZero = false;

  static constexpr T EmptyValue() { return std::numeric_limits<T>::max(); }
  static bool IsEmptyValue(T value) { return value == EmptyValue(); }
  static constexpr T DeletedValue() { return std::numeric_limits<T>::max() - 1; }
  static void ConstructDeletedValue(T& slot) { slot = DeletedValue(); }
  static bool IsDeletedValue(T value) { return value == DeletedValue(); }
};

template <typename T>
struct HashTraits<T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool>>>
    : IntHashTraits<T> {};

// ---------------------------------------------------------------------------
// 枚举：0 往往是合法枚举值，所以取底层类型的 max / max-1 作为特殊值。
// ---------------------------------------------------------------------------
template <typename T>
struct EnumHashTraits : GenericHashTraitsBase<T> {
  using U = std::underlying_type_t<T>;
  static unsigned GetHash(T key) { return HashIntegral(static_cast<U>(key)); }
  static constexpr T EmptyValue() { return static_cast<T>(std::numeric_limits<U>::max()); }
  static bool IsEmptyValue(T value) { return value == EmptyValue(); }
  static void ConstructDeletedValue(T& slot) {
    slot = static_cast<T>(std::numeric_limits<U>::max() - 1);
  }
  static bool IsDeletedValue(T value) {
    return value == static_cast<T>(std::numeric_limits<U>::max() - 1);
  }
};

template <typename T>
struct HashTraits<T, std::enable_if_t<std::is_enum_v<T>>> : EnumHashTraits<T> {};

// ---------------------------------------------------------------------------
// 浮点：空 = +inf，墓碑 = -inf；相等按位比较，这样 NaN 也能作为键（NaN != NaN）。
// ---------------------------------------------------------------------------
template <typename T>
struct FloatHashTraits : GenericHashTraitsBase<T> {
  static unsigned GetHash(T key) { return HashFloat(key); }
  static bool Equal(T a, T b) { return std::memcmp(&a, &b, sizeof(T)) == 0; }
  static constexpr T EmptyValue() { return std::numeric_limits<T>::infinity(); }
  static bool IsEmptyValue(T value) { return Equal(value, EmptyValue()); }
  static void ConstructDeletedValue(T& slot) { slot = -std::numeric_limits<T>::infinity(); }
  static bool IsDeletedValue(T value) {
    return Equal(value, -std::numeric_limits<T>::infinity());
  }
};

template <typename T>
struct HashTraits<T, std::enable_if_t<std::is_floating_point_v<T>>> : FloatHashTraits<T> {};

// ---------------------------------------------------------------------------
// 裸指针：空 = nullptr（全 0），墓碑 = (T*)-1。
// ---------------------------------------------------------------------------
template <typename P>
struct HashTraits<P*> : GenericHashTraitsBase<P*> {
  static constexpr bool kEmptyValueIsZero = true;
  static unsigned GetHash(const P* key) { return HashPointer(key); }
  static bool Equal(const P* a, const P* b) { return a == b; }
  static constexpr P* EmptyValue() { return nullptr; }
  static bool IsEmptyValue(const P* value) { return !value; }
  static P* DeletedValue() { return reinterpret_cast<P*>(-1); }
  static void ConstructDeletedValue(P*& slot) { slot = DeletedValue(); }
  static bool IsDeletedValue(const P* value) { return value == DeletedValue(); }
};

// ---------------------------------------------------------------------------
// 普通类：空 = T()，墓碑 = T(kHashTableDeletedValue)。GetHash 需由使用者提供：
//   template <> struct HashTraits<Foo> : SimpleClassHashTraits<Foo> {
//     static unsigned GetHash(const Foo&);
//   };
// ---------------------------------------------------------------------------
template <typename T>
struct SimpleClassHashTraits : GenericHashTraitsBase<T> {
  static constexpr bool kEmptyValueIsZero = true;
  static T EmptyValue() { return T(); }
  static bool IsEmptyValue(const T& value) { return value == EmptyValue(); }
  static void ConstructDeletedValue(T& slot) { new (&slot) T(kHashTableDeletedValue); }
  static bool IsDeletedValue(const T& value) { return value.IsHashTableDeletedValue(); }
};

// ---------------------------------------------------------------------------
// scoped_refptr<P>：可以直接用 P* 查找（PeekInType），避免为查找构造临时
// scoped_refptr 而产生一次无谓的 AddRef/Release。
// ---------------------------------------------------------------------------
template <typename P>
struct HashTraits<scoped_refptr<P>> : SimpleClassHashTraits<scoped_refptr<P>> {
  using T = scoped_refptr<P>;
  using PeekInType = const P*;

  static unsigned GetHash(const P* key) { return HashPointer(key); }
  static unsigned GetHash(const T& key) { return HashPointer(key.get()); }
  static bool Equal(const T& a, const T& b) { return a == b; }
  static bool Equal(const T& a, const P* b) { return a.get() == b; }
  static bool Equal(const P* a, const T& b) { return a == b.get(); }
  static bool IsEmptyValue(const T& value) { return !value; }
  static P* Peek(const T& value) { return value.get(); }
};

// ---------------------------------------------------------------------------
// unique_ptr<P>：没有墓碑构造函数，直接用"指向 -1 的 unique_ptr"占位，
// 依靠哈希表"墓碑永不析构"的约定保证不会 delete 它。
// ---------------------------------------------------------------------------
template <typename P>
struct HashTraits<std::unique_ptr<P>> : GenericHashTraitsBase<std::unique_ptr<P>> {
  using T = std::unique_ptr<P>;
  using PeekInType = const P*;
  static constexpr bool kEmptyValueIsZero = true;

  static unsigned GetHash(const P* key) { return HashPointer(key); }
  static unsigned GetHash(const T& key) { return HashPointer(key.get()); }
  static bool Equal(const T& a, const T& b) { return a == b; }
  static bool Equal(const T& a, const P* b) { return a.get() == b; }
  static bool Equal(const P* a, const T& b) { return a == b.get(); }
  static T EmptyValue() { return nullptr; }
  static bool IsEmptyValue(const T& value) { return !value; }
  static void ConstructDeletedValue(T& slot) { new (&slot) T(reinterpret_cast<P*>(-1)); }
  static bool IsDeletedValue(const T& value) { return value.get() == reinterpret_cast<P*>(-1); }
  static P* Peek(const T& value) { return value.get(); }
};

// ---------------------------------------------------------------------------
// std::pair<A, B>：哈希用 HashInts 组合；墓碑只看 first（first 为墓碑的键不能插入）。
// ---------------------------------------------------------------------------
template <typename FirstTraits, typename SecondTraits>
struct PairHashTraits
    : GenericHashTraitsBase<std::pair<typename FirstTraits::TraitType,
                                      typename SecondTraits::TraitType>> {
  using First = typename FirstTraits::TraitType;
  using Second = typename SecondTraits::TraitType;
  using T = std::pair<First, Second>;

  static constexpr bool kEmptyValueIsZero =
      FirstTraits::kEmptyValueIsZero && SecondTraits::kEmptyValueIsZero;
  static constexpr bool kNeedsDestruction =
      FirstTraits::kNeedsDestruction || SecondTraits::kNeedsDestruction;
  static constexpr bool kSafeToCompareToEmptyOrDeleted =
      FirstTraits::kSafeToCompareToEmptyOrDeleted &&
      SecondTraits::kSafeToCompareToEmptyOrDeleted;

  static unsigned GetHash(const T& p) {
    return HashInts(FirstTraits::GetHash(p.first), SecondTraits::GetHash(p.second));
  }
  static bool Equal(const T& a, const T& b) {
    return FirstTraits::Equal(a.first, b.first) && SecondTraits::Equal(a.second, b.second);
  }
  static T EmptyValue() { return T(FirstTraits::EmptyValue(), SecondTraits::EmptyValue()); }
  static bool IsEmptyValue(const T& value) {
    return FirstTraits::IsEmptyValue(value.first) && SecondTraits::IsEmptyValue(value.second);
  }
  static void ConstructDeletedValue(T& slot) {
    FirstTraits::ConstructDeletedValue(slot.first);
    // second 置为空值，使墓碑桶的内容是确定的（墓碑桶整体都不会被析构）。
    new (&slot.second) Second(SecondTraits::EmptyValue());
  }
  static bool IsDeletedValue(const T& value) { return FirstTraits::IsDeletedValue(value.first); }
};

template <typename A, typename B>
struct HashTraits<std::pair<A, B>> : PairHashTraits<HashTraits<A>, HashTraits<B>> {};

// ---------------------------------------------------------------------------
// 哈希表内部使用的辅助判断。
// ---------------------------------------------------------------------------
template <typename Traits, typename T>
inline bool IsHashTraitsEmptyValue(const T& value) {
  return Traits::IsEmptyValue(value);
}

template <typename Traits, typename T>
inline bool IsHashTraitsDeletedValue(const T& value) {
  return Traits::IsDeletedValue(value);
}

template <typename Traits, typename T>
inline bool IsHashTraitsEmptyOrDeletedValue(const T& value) {
  return IsHashTraitsEmptyValue<Traits>(value) || IsHashTraitsDeletedValue<Traits>(value);
}

}  // namespace WTF

using WTF::HashTraits;

#endif  // WTF_HASH_TRAITS_H_
