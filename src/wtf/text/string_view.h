// WTF::StringView：不拥有内存的字符串"视图"（对应 Blink wtf/text/string_view.h）。
//
// 用于函数参数：一个 `StringView` 形参可以同时接受 StringImpl、String（Step 13）、
// 字符串字面量、LChar/UChar 缓冲区，而无需为每种来源各写一个重载，也无需分配。
//
// 一个小巧的设计：视图需要知道字符是 8 位还是 16 位，但不想为此多存一个字段。
// Blink 的做法是让 impl_ 永不为空：
//   - 来自 StringImpl 时，impl_ 就指向它（之后可零拷贝地"转回"字符串，见 SharedImpl）；
//   - 来自原始 LChar 缓冲区时，impl_ 指向静态 8 位空串；来自 UChar 时指向静态 16 位空串。
// 于是 Is8Bit() 只需问 impl_，而空串是静态的，不存在生命周期问题。
//
// 和 std::string_view 一样：视图不延长底层数据的生命周期，调用者需保证数据有效。
#ifndef WTF_TEXT_STRING_VIEW_H_
#define WTF_TEXT_STRING_VIEW_H_

#include <cstring>

#include "wtf/allocator/allocator.h"
#include "wtf/text/string_impl.h"

namespace WTF {

class AtomicString;
class String;

class StringView {
  DISALLOW_NEW();

 public:
  // 空视图（IsNull() 为真）。
  StringView() : impl_(StringImpl::Empty()) {}

  // 来自 String / AtomicString（分别定义在 wtf_string.h / atomic_string.h，避免循环包含）。
  StringView(const String& string);        // NOLINT
  StringView(const AtomicString& string);  // NOLINT

  // 来自 StringImpl；impl 为空指针时得到空视图。
  StringView(const StringImpl* impl) {  // NOLINT
    if (!impl) {
      impl_ = StringImpl::Empty();
      return;
    }
    impl_ = impl;
    bytes_ = impl->Bytes();
    length_ = impl->length();
  }
  StringView(const StringImpl* impl, wtf_size_t offset) : StringView(StringView(impl), offset) {}
  StringView(const StringImpl* impl, wtf_size_t offset, wtf_size_t length)
      : StringView(StringView(impl), offset, length) {}
  StringView(const scoped_refptr<StringImpl>& impl) : StringView(impl.get()) {}  // NOLINT

  // 来自另一个视图的一段。
  StringView(const StringView& view, wtf_size_t offset) : StringView(view, offset, view.length_ - offset) {}
  StringView(const StringView& view, wtf_size_t offset, wtf_size_t length)
      : impl_(view.impl_), length_(length) {
    DCHECK_LE(offset, view.length_);
    DCHECK_LE(length, view.length_ - offset);
    bytes_ = view.Is8Bit()
                 ? static_cast<const void*>(view.Characters8() + offset)
                 : static_cast<const void*>(view.Characters16() + offset);
  }

  // 来自原始字符。
  StringView(const LChar* chars, wtf_size_t length)
      : impl_(StringImpl::Empty()), bytes_(chars), length_(length) {}
  StringView(const char* chars, wtf_size_t length)
      : StringView(reinterpret_cast<const LChar*>(chars), length) {}
  StringView(const char* chars)  // NOLINT
      : StringView(chars, chars ? static_cast<wtf_size_t>(std::strlen(chars)) : 0) {}
  StringView(const UChar* chars, wtf_size_t length)
      : impl_(StringImpl::Empty16Bit()), bytes_(chars), length_(length) {}

  StringView(const StringView&) = default;
  StringView& operator=(const StringView&) = default;

  bool IsNull() const { return !bytes_; }
  bool empty() const { return !length_; }
  bool IsEmpty() const { return empty(); }
  wtf_size_t length() const { return length_; }
  bool Is8Bit() const { return impl_->Is8Bit(); }

  const LChar* Characters8() const {
    DCHECK(Is8Bit());
    return static_cast<const LChar*>(bytes_);
  }
  const UChar* Characters16() const {
    DCHECK(!Is8Bit());
    return static_cast<const UChar*>(bytes_);
  }
  const void* Bytes() const { return bytes_; }

  UChar operator[](wtf_size_t i) const {
    DCHECK_LT(i, length_);
    return Is8Bit() ? Characters8()[i] : Characters16()[i];
  }

  // 若视图恰好覆盖了整个 StringImpl，返回它（可零拷贝共享）；否则返回 nullptr。
  StringImpl* SharedImpl() const {
    if (bytes_ == impl_->Bytes() && length_ == impl_->length())
      return const_cast<StringImpl*>(impl_);
    return nullptr;
  }

  // 得到一个持有这段内容的 StringImpl：能共享就共享，否则拷贝。空视图返回 nullptr。
  scoped_refptr<StringImpl> ToImpl() const {
    if (IsNull())
      return nullptr;
    if (StringImpl* impl = SharedImpl())
      return impl;
    if (Is8Bit())
      return StringImpl::Create(Characters8(), length_);
    return StringImpl::Create(Characters16(), length_);
  }

  // 与 StringImpl 相同的哈希（逐字符计算，不缓存）。
  unsigned GetHash() const {
    if (StringImpl* impl = SharedImpl())
      return impl->GetHash();
    if (Is8Bit())
      return StringHasher::ComputeHashAndMaskTop8Bits(Characters8(), length_);
    return StringHasher::ComputeHashAndMaskTop8Bits(Characters16(), length_);
  }

  bool ContainsOnlyASCIIOrEmpty() const;

  // 对 8/16 位分别调用 f(const CharType* chars, wtf_size_t length)，消除到处可见的 if/else。
  template <typename Func>
  decltype(auto) VisitCharacters(Func&& f) const {
    if (Is8Bit())
      return f(Characters8(), length_);
    return f(Characters16(), length_);
  }

 private:
  const StringImpl* impl_;
  const void* bytes_ = nullptr;
  wtf_size_t length_ = 0;
};

bool EqualStringView(const StringView& a, const StringView& b);
bool EqualIgnoringASCIICase(const StringView& a, const StringView& b);

inline bool operator==(const StringView& a, const StringView& b) {
  return EqualStringView(a, b);
}
inline bool operator!=(const StringView& a, const StringView& b) {
  return !EqualStringView(a, b);
}

}  // namespace WTF

using WTF::StringView;

#endif  // WTF_TEXT_STRING_VIEW_H_
