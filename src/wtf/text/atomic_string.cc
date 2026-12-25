#include "wtf/text/atomic_string.h"

#include <cstring>
#include <ostream>

#include "wtf/std_lib_extras.h"

namespace WTF {

AtomicString::AtomicString(const char* chars)
    : AtomicString(chars, chars ? static_cast<wtf_size_t>(std::strlen(chars)) : 0) {}

AtomicString::AtomicString(const StringView& view) {
  if (view.IsNull())
    return;
  // 视图恰好覆盖一个完整的 StringImpl 时，可以零拷贝地把它放进表里。
  if (StringImpl* shared = view.SharedImpl()) {
    string_ = AtomicStringTable::Instance().Add(shared);
    return;
  }
  string_ = view.Is8Bit() ? AtomicStringTable::Instance().Add(view.Characters8(), view.length())
                          : AtomicStringTable::Instance().Add(view.Characters16(), view.length());
}

AtomicString AtomicString::FromUTF8(const char* data, size_t length) {
  if (!data)
    return AtomicString();
  return AtomicString(AtomicStringTable::Instance().AddUTF8(data, data + length), AlreadyAtomicTag());
}

AtomicString AtomicString::FromUTF8(const char* data) {
  return data ? FromUTF8(data, std::strlen(data)) : AtomicString();
}

AtomicString AtomicString::LowerASCII() const {
  StringImpl* impl = Impl();
  if (!impl || impl->IsLowerASCII())
    return *this;
  return AtomicString(string_.LowerASCII());
}

AtomicString AtomicString::UpperASCII() const {
  String upper = string_.UpperASCII();
  if (upper.Impl() == Impl())
    return *this;
  return AtomicString(upper);
}

AtomicString AtomicString::WeakFind(const StringView& view) {
  return AtomicString(String(AtomicStringTable::Instance().WeakFind(view)), AlreadyAtomicTag());
}

std::ostream& operator<<(std::ostream& out, const AtomicString& s) {
  return out << s.GetString();
}

const AtomicString& NullAtom() {
  DEFINE_STATIC_LOCAL(const AtomicString, null_atom, ());
  return null_atom;
}

const AtomicString& EmptyAtom() {
  // 静态空串在每个线程的表里都存在，因此这个对象可以被所有线程共享。
  DEFINE_STATIC_LOCAL(const AtomicString, empty_atom, (StringImpl::Empty()));
  return empty_atom;
}

}  // namespace WTF
