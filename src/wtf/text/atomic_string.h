// AtomicString：驻留（interned）字符串（对应 Blink wtf/text/atomic_string.h）。
//
// 同一线程中，内容相同的 AtomicString 一定共享同一个 StringImpl。因此：
//   - operator== 只比较指针，O(1)；
//   - 作为哈希键时，哈希值早已缓存在 StringImpl 中，相等判断也是比较指针；
//   - 大量重复的名字（标签名、属性名、CSS 属性名、事件类型……）在内存中只存一份。
//
// 代价：构造时需要查表（计算哈希 + 一次哈希表查找），只有命中失败时才分配。
// 所以 Blink 把"会被反复比较、反复用作键"的字符串设计成 AtomicString，
// 而把"内容只用一两次"的字符串（如文本节点内容）保留为 String。
#ifndef WTF_TEXT_ATOMIC_STRING_H_
#define WTF_TEXT_ATOMIC_STRING_H_

#include "wtf/text/atomic_string_table.h"
#include "wtf/text/wtf_string.h"

namespace WTF {

class AtomicString {
 public:
  AtomicString() = default;
  AtomicString(const LChar* chars, wtf_size_t length)
      : string_(AtomicStringTable::Instance().Add(chars, length)) {}
  AtomicString(const char* chars, wtf_size_t length)
      : AtomicString(reinterpret_cast<const LChar*>(chars), length) {}
  AtomicString(const UChar* chars, wtf_size_t length)
      : string_(AtomicStringTable::Instance().Add(chars, length)) {}
  // 以 NUL 结尾的 Latin-1 字面量。
  AtomicString(const char* chars);  // NOLINT
  // 从 String 原子化：命中时复用表中已有的实例，否则把 String 的 StringImpl 直接放进表里（零拷贝）。
  explicit AtomicString(const String& string)
      : string_(AtomicStringTable::Instance().Add(string.Impl())) {}
  explicit AtomicString(StringImpl* impl) : string_(AtomicStringTable::Instance().Add(impl)) {}
  explicit AtomicString(const StringView& view);

  explicit AtomicString(HashTableDeletedValueType) : string_(kHashTableDeletedValue) {}
  bool IsHashTableDeletedValue() const { return string_.IsHashTableDeletedValue(); }

  // 非法 UTF-8 返回 null AtomicString。
  static AtomicString FromUTF8(const char* data, size_t length);
  static AtomicString FromUTF8(const char* data);

  // ---- 转为 String：零开销（共享同一个 StringImpl） ----
  operator const String&() const { return string_; }  // NOLINT
  const String& GetString() const { return string_; }
  StringImpl* Impl() const { return string_.Impl(); }

  bool IsNull() const { return string_.IsNull(); }
  bool empty() const { return string_.empty(); }
  bool IsEmpty() const { return empty(); }
  wtf_size_t length() const { return string_.length(); }
  bool Is8Bit() const { return string_.Is8Bit(); }
  const LChar* Characters8() const { return string_.Characters8(); }
  const UChar* Characters16() const { return string_.Characters16(); }
  UChar operator[](wtf_size_t i) const { return string_[i]; }

  wtf_size_t find(UChar c, wtf_size_t start = 0) const { return string_.find(c, start); }
  wtf_size_t find(const StringView& s, wtf_size_t start = 0) const { return string_.find(s, start); }
  bool Contains(UChar c) const { return string_.Contains(c); }
  bool Contains(const StringView& s) const { return string_.Contains(s); }
  bool StartsWith(const StringView& s) const { return string_.StartsWith(s); }
  bool EndsWith(const StringView& s) const { return string_.EndsWith(s); }

  // 返回原子串。已是小写时直接返回自身（不查表、不分配）。
  AtomicString LowerASCII() const;
  AtomicString UpperASCII() const;

  std::string Utf8() const { return string_.Utf8(); }

  // 当前线程表中是否存在该内容的原子串（不插入）。存在时返回它，否则返回 null。
  static AtomicString WeakFind(const StringView& view);

 private:
  // 已确认是原子串（或 null）的 String 直接包装，不再查表。
  struct AlreadyAtomicTag {};
  AtomicString(String string, AlreadyAtomicTag) : string_(std::move(string)) {
    DCHECK(string_.IsNull() || string_.Impl()->IsAtomic());
  }

  String string_;
};

static_assert(sizeof(AtomicString) == sizeof(void*), "AtomicString 只是一个指针");

// ---- 比较 ----
// AtomicString 之间：只比较指针（这是 AtomicString 存在的意义）。
inline bool operator==(const AtomicString& a, const AtomicString& b) {
  return a.Impl() == b.Impl();
}
inline bool operator!=(const AtomicString& a, const AtomicString& b) {
  return !(a == b);
}
// 与 String / 字面量：比较内容。
inline bool operator==(const AtomicString& a, const String& b) {
  return a.GetString() == b;
}
inline bool operator==(const String& a, const AtomicString& b) {
  return b == a;
}
inline bool operator!=(const AtomicString& a, const String& b) {
  return !(a == b);
}
inline bool operator!=(const String& a, const AtomicString& b) {
  return !(b == a);
}
inline bool operator==(const AtomicString& a, const char* b) {
  return a.GetString() == b;
}
inline bool operator==(const char* a, const AtomicString& b) {
  return b == a;
}
inline bool operator!=(const AtomicString& a, const char* b) {
  return !(a == b);
}
inline bool operator!=(const char* a, const AtomicString& b) {
  return !(b == a);
}

std::ostream& operator<<(std::ostream& out, const AtomicString& s);

inline StringView::StringView(const AtomicString& string) : StringView(string.Impl()) {}

// 作为哈希键：哈希取缓存值（原子化时必然已计算），相等只比较指针。
template <>
struct HashTraits<AtomicString> : SimpleClassHashTraits<AtomicString> {
  static unsigned GetHash(const AtomicString& s) { return s.Impl()->ExistingHash(); }
  static bool Equal(const AtomicString& a, const AtomicString& b) { return a == b; }
  static bool IsEmptyValue(const AtomicString& s) { return s.IsNull(); }
};

template <>
struct VectorTraits<AtomicString> : SimpleClassVectorTraits<AtomicString> {};

// 常用原子串（Blink 的 g_null_atom / g_empty_atom）。
const AtomicString& NullAtom();
const AtomicString& EmptyAtom();

}  // namespace WTF

using WTF::AtomicString;

#endif  // WTF_TEXT_ATOMIC_STRING_H_
