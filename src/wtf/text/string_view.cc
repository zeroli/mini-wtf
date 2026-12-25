#include "wtf/text/string_view.h"

#include "wtf/text/ascii_fast_path.h"

namespace WTF {

bool StringView::ContainsOnlyASCIIOrEmpty() const {
  if (StringImpl* impl = SharedImpl())
    return impl->ContainsOnlyASCIIOrEmpty();
  return VisitCharacters(
      [](const auto* chars, wtf_size_t length) { return CharactersAreAllASCII(chars, length); });
}

bool EqualStringView(const StringView& a, const StringView& b) {
  if (a.IsNull() || b.IsNull())
    return a.IsNull() == b.IsNull();
  if (a.length() != b.length())
    return false;
  if (a.Bytes() == b.Bytes() && a.Is8Bit() == b.Is8Bit())
    return true;
  // 双重分派：把两侧的 8/16 位组合展开成 4 种 EqualChars 实例。
  return a.VisitCharacters([&](const auto* a_chars, wtf_size_t length) {
    return b.VisitCharacters(
        [&](const auto* b_chars, wtf_size_t) { return EqualChars(a_chars, b_chars, length); });
  });
}

bool EqualIgnoringASCIICase(const StringView& a, const StringView& b) {
  if (a.IsNull() || b.IsNull())
    return a.IsNull() == b.IsNull();
  if (a.length() != b.length())
    return false;
  return a.VisitCharacters([&](const auto* a_chars, wtf_size_t length) {
    return b.VisitCharacters([&](const auto* b_chars, wtf_size_t) {
      return EqualCharsIgnoringASCIICase(a_chars, b_chars, length);
    });
  });
}

}  // namespace WTF
