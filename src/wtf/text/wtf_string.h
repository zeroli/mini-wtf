// WTF::String：Blink 中最常用的字符串类型（对应 Blink wtf/text/wtf_string.h）。
//
// String 只有一个成员：scoped_refptr<StringImpl>。因此
//  - sizeof(String) == sizeof(void*)；
//  - 拷贝 = 引用计数 +1，移动 = 指针转移，都不拷贝字符；
//  - StringImpl 不可变，所以所有"修改"操作（LowerASCII、Replace、StripWhiteSpace…）都返回新 String；
//    若结果与原串相同（如已是小写），直接返回原串，不分配。
//
// null 与 empty：
//   String()    —— null，impl_ 为空指针，对应 JS/IDL 的 null；
//   String("")  —— empty，指向静态空串。
//   两者 empty() 都为 true，但 IsNull() 不同，且 null != ""。
#ifndef WTF_TEXT_WTF_STRING_H_
#define WTF_TEXT_WTF_STRING_H_

#include <iosfwd>
#include <new>
#include <string>

#include "wtf/hash_traits.h"
#include "wtf/text/string_impl.h"
#include "wtf/text/string_view.h"
#include "wtf/vector.h"

namespace WTF {

class String {
 public:
  String() = default;
  String(const LChar* characters, wtf_size_t length);
  String(const char* characters, wtf_size_t length);
  String(const UChar* characters, wtf_size_t length);
  // 以 NUL 结尾的 Latin-1 字符串（不是 UTF-8！UTF-8 请用 FromUTF8）。
  String(const char* characters);  // NOLINT
  String(StringImpl* impl) : impl_(impl) {}                        // NOLINT
  String(scoped_refptr<StringImpl> impl) : impl_(std::move(impl)) {}  // NOLINT
  explicit String(const StringView& view) : impl_(view.ToImpl()) {}

  // 哈希表墓碑（见 HashTraits<String>）。
  explicit String(HashTableDeletedValueType) : impl_(kHashTableDeletedValue) {}
  bool IsHashTableDeletedValue() const { return impl_.IsHashTableDeletedValue(); }

  // ---- 基本属性 ----
  bool IsNull() const { return !impl_; }
  bool empty() const { return !impl_ || !impl_->length(); }
  bool IsEmpty() const { return empty(); }
  wtf_size_t length() const { return impl_ ? impl_->length() : 0; }
  bool Is8Bit() const { return !impl_ || impl_->Is8Bit(); }
  const LChar* Characters8() const { return impl_ ? impl_->Characters8() : nullptr; }
  const UChar* Characters16() const { return impl_ ? impl_->Characters16() : nullptr; }
  UChar operator[](wtf_size_t i) const {
    DCHECK(impl_);
    return (*impl_)[i];
  }
  StringImpl* Impl() const { return impl_.get(); }
  scoped_refptr<StringImpl> ReleaseImpl() { return std::move(impl_); }
  bool ContainsOnlyASCIIOrEmpty() const { return !impl_ || impl_->ContainsOnlyASCIIOrEmpty(); }

  // ---- 查找（未找到返回 kNotFound） ----
  wtf_size_t find(UChar c, wtf_size_t start = 0) const;
  wtf_size_t find(const StringView& pattern, wtf_size_t start = 0) const;
  wtf_size_t FindIgnoringASCIICase(const StringView& pattern, wtf_size_t start = 0) const;
  wtf_size_t ReverseFind(UChar c, wtf_size_t start = kNotFound) const;
  wtf_size_t ReverseFind(const StringView& pattern, wtf_size_t start = kNotFound) const;
  bool Contains(UChar c) const { return find(c) != kNotFound; }
  bool Contains(const StringView& pattern) const { return find(pattern) != kNotFound; }
  bool StartsWith(UChar c) const { return length() && (*this)[0] == c; }
  bool StartsWith(const StringView& prefix) const;
  bool StartsWithIgnoringASCIICase(const StringView& prefix) const;
  bool EndsWith(UChar c) const { return length() && (*this)[length() - 1] == c; }
  bool EndsWith(const StringView& suffix) const;

  // ---- 截取 ----
  String Substring(wtf_size_t start, wtf_size_t length = kNotFound) const;
  String Left(wtf_size_t length) const { return Substring(0, length); }
  String Right(wtf_size_t length) const;

  // ---- 变换（返回新串；无变化时返回自身） ----
  String LowerASCII() const;
  String UpperASCII() const;
  String StripWhiteSpace() const;
  String SimplifyWhiteSpace() const;  // 去首尾空白，并把内部连续空白折叠为一个空格
  String Replace(UChar old_char, UChar new_char) const;
  String Replace(const StringView& pattern, const StringView& replacement) const;
  String Remove(wtf_size_t start, wtf_size_t length = 1) const;

  // ---- 分割 ----
  void Split(const StringView& separator, bool allow_empty_entries, Vector<String>& result) const;
  void Split(UChar separator, bool allow_empty_entries, Vector<String>& result) const;
  Vector<String> Split(UChar separator) const {
    Vector<String> result;
    Split(separator, false, result);
    return result;
  }

  // ---- 数字 ----
  static String Number(int value);
  static String Number(unsigned value);
  static String Number(int64_t value);
  static String Number(uint64_t value);
  // 最短的、可精确往返的十进制表示（与 ECMAScript Number.prototype.toString 一致的数字部分）。
  static String Number(double value);
  // 允许首尾空白与正负号；溢出、空串、含其他字符时 *ok = false 并返回 0。
  int ToInt(bool* ok = nullptr) const;
  unsigned ToUInt(bool* ok = nullptr) const;
  int64_t ToInt64(bool* ok = nullptr) const;
  double ToDouble(bool* ok = nullptr) const;

  // ---- 编码 ----
  // 非法 UTF-8 返回 null String。全 ASCII 输入直接构造 8 位串；结果若全部 <= 0xFF 也收窄为 8 位。
  static String FromUTF8(const char* data, size_t length);
  static String FromUTF8(const char* data);
  static String FromUTF8(const std::string& s) { return FromUTF8(s.data(), s.size()); }
  // 非法片段替换为 U+FFFD。
  static String FromUTF8Lenient(const char* data, size_t length);
  // 编码为 UTF-8；孤立代理编码为 U+FFFD。
  std::string Utf8() const;
  // 仅调试用：非 Latin-1 字符输出为 '?'。
  std::string Latin1() const;

  // ---- 线程 ----
  // StringImpl 的引用计数非原子，不能被两个线程同时持有。跨线程传递前需深拷贝。
  String IsolatedCopy() const;
  bool IsSafeToSendToAnotherThread() const;

  void swap(String& other) { impl_.swap(other.impl_); }

 private:
  scoped_refptr<StringImpl> impl_;
};

static_assert(sizeof(String) == sizeof(void*), "String 只是一个指针");

// ---- 比较：统一走 StringView，因此 String 可以与字面量、UChar 缓冲区直接比较 ----
inline bool operator==(const String& a, const String& b) {
  return Equal(a.Impl(), b.Impl());
}
inline bool operator!=(const String& a, const String& b) {
  return !(a == b);
}
inline bool operator==(const String& a, const char* b) {
  return EqualStringView(StringView(a.Impl()), StringView(b));
}
inline bool operator==(const char* a, const String& b) {
  return b == a;
}
inline bool operator!=(const String& a, const char* b) {
  return !(a == b);
}
inline bool operator!=(const char* a, const String& b) {
  return !(b == a);
}
bool operator<(const String& a, const String& b);  // 按 UTF-16 码元的字典序
inline bool EqualIgnoringASCIICase(const String& a, const String& b) {
  return EqualIgnoringASCIICase(a.Impl(), b.Impl());
}

std::ostream& operator<<(std::ostream& out, const String& s);

// StringView 从 String 构造：在这里定义，避免 string_view.h 依赖 wtf_string.h。
inline StringView::StringView(const String& string) : StringView(string.Impl()) {}

// String 作为哈希表键：空值是 null String（全 0，可 memset 建表），墓碑是指针 -1。
template <>
struct HashTraits<String> : GenericHashTraitsBase<String> {
  static constexpr bool kEmptyValueIsZero = true;
  // 墓碑的 impl_ 是 (StringImpl*)-1，operator== 会解引用它，所以不能拿来比较
  // （Blink 同样把它设为 false）。
  static constexpr bool kSafeToCompareToEmptyOrDeleted = false;
  static unsigned GetHash(const String& s) { return s.Impl()->GetHash(); }
  static bool Equal(const String& a, const String& b) { return a == b; }
  static String EmptyValue() { return String(); }
  static bool IsEmptyValue(const String& s) { return s.IsNull(); }
  static void ConstructDeletedValue(String& slot) { new (&slot) String(kHashTableDeletedValue); }
  static bool IsDeletedValue(const String& s) { return s.IsHashTableDeletedValue(); }
};

// String 只是一个 scoped_refptr，可以 memcpy 移动、memset 初始化。
template <>
struct VectorTraits<String> : SimpleClassVectorTraits<String> {};

}  // namespace WTF

using WTF::String;

#endif  // WTF_TEXT_WTF_STRING_H_
