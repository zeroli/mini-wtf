#include "wtf/text/wtf_string.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <ostream>

#include "wtf/text/ascii_fast_path.h"
#include "wtf/text/unicode.h"
#include "wtf/text/utf8.h"

namespace WTF {

String::String(const LChar* characters, wtf_size_t length)
    : impl_(characters ? StringImpl::Create(characters, length) : nullptr) {}

String::String(const char* characters, wtf_size_t length)
    : String(reinterpret_cast<const LChar*>(characters), length) {}

String::String(const UChar* characters, wtf_size_t length)
    : impl_(characters ? StringImpl::Create(characters, length) : nullptr) {}

String::String(const char* characters)
    : String(characters, characters ? static_cast<wtf_size_t>(std::strlen(characters)) : 0) {}

// ===========================================================================
// 查找
// ===========================================================================

namespace {

template <typename CharType>
wtf_size_t FindChar(const CharType* chars, wtf_size_t length, UChar c, wtf_size_t start) {
  if (start >= length)
    return kNotFound;
  if constexpr (sizeof(CharType) == 1) {
    if (c > 0xFF)
      return kNotFound;  // 8 位串里不可能出现
    // memchr 由 libc 用 SIMD 实现，比手写循环快得多。
    const void* p = std::memchr(chars + start, c, length - start);
    return p ? static_cast<wtf_size_t>(static_cast<const CharType*>(p) - chars) : kNotFound;
  } else {
    for (wtf_size_t i = start; i < length; ++i) {
      if (chars[i] == c)
        return i;
    }
    return kNotFound;
  }
}

// Blink 的子串查找：用"字符之和"作为滚动哈希（Karp-Rabin 的简化版）。
// 窗口右移一格只需 +新字符 -旧字符，只有和相等时才逐字比较。
// 和比真正的多项式哈希更容易碰撞，但计算极便宜，对真实文本足够好。
template <typename SearchChar, typename MatchChar>
wtf_size_t FindInner(const SearchChar* search, const MatchChar* match, wtf_size_t index,
                     wtf_size_t search_length, wtf_size_t match_length) {
  wtf_size_t delta = search_length - match_length;
  unsigned search_hash = 0;
  unsigned match_hash = 0;
  for (wtf_size_t i = 0; i < match_length; ++i) {
    search_hash += search[i];
    match_hash += match[i];
  }
  wtf_size_t i = 0;
  while (search_hash != match_hash || !EqualChars(search + i, match, match_length)) {
    if (i == delta)
      return kNotFound;
    search_hash += search[i + match_length];
    search_hash -= search[i];
    ++i;
  }
  return index + i;
}

template <typename SearchChar, typename MatchChar>
wtf_size_t ReverseFindInner(const SearchChar* search, const MatchChar* match, wtf_size_t start,
                            wtf_size_t match_length) {
  unsigned search_hash = 0;
  unsigned match_hash = 0;
  for (wtf_size_t i = 0; i < match_length; ++i) {
    search_hash += search[start + i];
    match_hash += match[i];
  }
  while (search_hash != match_hash || !EqualChars(search + start, match, match_length)) {
    if (!start)
      return kNotFound;
    --start;
    search_hash -= search[start + match_length];
    search_hash += search[start];
  }
  return start;
}

}  // namespace

wtf_size_t String::find(UChar c, wtf_size_t start) const {
  if (!impl_)
    return kNotFound;
  return StringView(*this).VisitCharacters(
      [&](const auto* chars, wtf_size_t length) { return FindChar(chars, length, c, start); });
}

wtf_size_t String::find(const StringView& pattern, wtf_size_t start) const {
  if (!impl_ || pattern.IsNull())
    return kNotFound;
  wtf_size_t length = this->length();
  wtf_size_t match_length = pattern.length();
  if (start > length)
    return kNotFound;
  if (!match_length)
    return start;
  if (match_length == 1)
    return find(pattern[0], start);
  if (match_length > length - start)
    return kNotFound;
  StringView search(StringView(*this), start);
  return search.VisitCharacters([&](const auto* s, wtf_size_t search_length) {
    return pattern.VisitCharacters([&](const auto* m, wtf_size_t) {
      return FindInner(s, m, start, search_length, match_length);
    });
  });
}

wtf_size_t String::FindIgnoringASCIICase(const StringView& pattern, wtf_size_t start) const {
  if (!impl_ || pattern.IsNull())
    return kNotFound;
  wtf_size_t length = this->length();
  wtf_size_t match_length = pattern.length();
  if (start > length || match_length > length - start)
    return kNotFound;
  wtf_size_t delta = length - start - match_length;
  return StringView(*this).VisitCharacters([&](const auto* s, wtf_size_t) {
    return pattern.VisitCharacters([&](const auto* m, wtf_size_t) -> wtf_size_t {
      for (wtf_size_t i = 0; i <= delta; ++i) {
        if (EqualCharsIgnoringASCIICase(s + start + i, m, match_length))
          return start + i;
      }
      return kNotFound;
    });
  });
}

wtf_size_t String::ReverseFind(UChar c, wtf_size_t start) const {
  if (empty())
    return kNotFound;
  start = std::min(start, length() - 1);
  return StringView(*this).VisitCharacters([&](const auto* chars, wtf_size_t) -> wtf_size_t {
    for (wtf_size_t i = start + 1; i-- > 0;) {
      if (chars[i] == c)
        return i;
    }
    return kNotFound;
  });
}

wtf_size_t String::ReverseFind(const StringView& pattern, wtf_size_t start) const {
  if (!impl_ || pattern.IsNull())
    return kNotFound;
  wtf_size_t length = this->length();
  wtf_size_t match_length = pattern.length();
  if (match_length > length)
    return kNotFound;
  start = std::min(start, length - match_length);
  if (!match_length)
    return start;
  return StringView(*this).VisitCharacters([&](const auto* s, wtf_size_t) {
    return pattern.VisitCharacters(
        [&](const auto* m, wtf_size_t) { return ReverseFindInner(s, m, start, match_length); });
  });
}

bool String::StartsWith(const StringView& prefix) const {
  if (prefix.length() > length())
    return false;
  if (prefix.empty())
    return true;
  return EqualStringView(StringView(StringView(*this), 0, prefix.length()), prefix);
}

bool String::StartsWithIgnoringASCIICase(const StringView& prefix) const {
  if (prefix.length() > length())
    return false;
  if (prefix.empty())
    return true;
  return EqualIgnoringASCIICase(StringView(StringView(*this), 0, prefix.length()), prefix);
}

bool String::EndsWith(const StringView& suffix) const {
  if (suffix.length() > length())
    return false;
  if (suffix.empty())
    return true;
  return EqualStringView(StringView(StringView(*this), length() - suffix.length()), suffix);
}

// ===========================================================================
// 截取与变换
// ===========================================================================

String String::Substring(wtf_size_t start, wtf_size_t length) const {
  if (!impl_)
    return String();
  return impl_->Substring(start, length);
}

String String::Right(wtf_size_t length) const {
  wtf_size_t total = this->length();
  if (length >= total)
    return *this;
  return Substring(total - length, length);
}

namespace {

// 按原位宽逐字符映射出一个新 StringImpl。
template <typename CharType, typename Func>
scoped_refptr<StringImpl> MapCharacters(const CharType* chars, wtf_size_t length, Func f) {
  CharType* out;
  scoped_refptr<StringImpl> impl = StringImpl::CreateUninitialized(length, out);
  for (wtf_size_t i = 0; i < length; ++i)
    out[i] = f(chars[i]);
  return impl;
}

}  // namespace

String String::LowerASCII() const {
  // 快路径：缓存的 IsLowerASCII 标志告诉我们没什么可转换的——零分配。
  if (!impl_ || impl_->IsLowerASCII())
    return *this;
  return StringView(*this).VisitCharacters([](const auto* chars, wtf_size_t length) {
    return MapCharacters(chars, length, [](auto c) { return ToASCIILower(c); });
  });
}

String String::UpperASCII() const {
  if (!impl_)
    return *this;
  return StringView(*this).VisitCharacters([&](const auto* chars, wtf_size_t length) -> String {
    if (std::none_of(chars, chars + length, [](auto c) { return IsASCIILower(c); }))
      return *this;
    return MapCharacters(chars, length, [](auto c) { return ToASCIIUpper(c); });
  });
}

String String::StripWhiteSpace() const {
  if (empty())
    return *this;
  return StringView(*this).VisitCharacters([&](const auto* chars, wtf_size_t length) -> String {
    wtf_size_t start = 0;
    wtf_size_t end = length;
    while (start < end && IsASCIISpace(chars[start]))
      ++start;
    while (end > start && IsASCIISpace(chars[end - 1]))
      --end;
    if (start == 0 && end == length)
      return *this;
    return Substring(start, end - start);
  });
}

String String::SimplifyWhiteSpace() const {
  if (empty())
    return *this;
  return StringView(*this).VisitCharacters([&](const auto* chars, wtf_size_t length) -> String {
    using CharType = std::remove_cv_t<std::remove_pointer_t<decltype(chars)>>;
    Vector<CharType> out;
    out.ReserveInitialCapacity(length);
    wtf_size_t i = 0;
    while (true) {
      while (i < length && IsASCIISpace(chars[i]))
        ++i;
      if (i == length)
        break;
      if (!out.empty())
        out.push_back(' ');
      while (i < length && !IsASCIISpace(chars[i]))
        out.push_back(chars[i++]);
    }
    // 没有任何变化（常见情况）时返回自身，避免分配。
    if (out.size() == length && EqualChars(out.data(), chars, length))
      return *this;
    return StringImpl::Create(out.data(), out.size());
  });
}

String String::Replace(UChar old_char, UChar new_char) const {
  wtf_size_t first = find(old_char);
  if (first == kNotFound || old_char == new_char)
    return *this;
  wtf_size_t length = this->length();
  if (Is8Bit()) {
    const LChar* chars = Characters8();
    if (new_char <= 0xFF) {
      return MapCharacters(chars, length, [&](LChar c) {
        return c == old_char ? static_cast<LChar>(new_char) : c;
      });
    }
    // 新字符超出 Latin-1：结果必须升级为 16 位。
    UChar* out;
    scoped_refptr<StringImpl> impl = StringImpl::CreateUninitialized(length, out);
    for (wtf_size_t i = 0; i < length; ++i)
      out[i] = chars[i] == old_char ? new_char : chars[i];
    return impl;
  }
  return MapCharacters(Characters16(), length,
                       [&](UChar c) { return c == old_char ? new_char : c; });
}

namespace {

template <typename OutChar>
struct CharacterWriter {
  OutChar* out;
  void Append(const StringView& view) {
    view.VisitCharacters([&](const auto* chars, wtf_size_t length) {
      for (wtf_size_t i = 0; i < length; ++i)
        *out++ = static_cast<OutChar>(chars[i]);
    });
  }
};

template <typename OutChar>
String BuildReplaced(const String& source, const Vector<wtf_size_t>& positions,
                     wtf_size_t pattern_length, const StringView& replacement,
                     wtf_size_t new_length) {
  OutChar* out;
  scoped_refptr<StringImpl> impl = StringImpl::CreateUninitialized(new_length, out);
  CharacterWriter<OutChar> writer{out};
  StringView view(source);
  wtf_size_t from = 0;
  for (wtf_size_t pos : positions) {
    writer.Append(StringView(view, from, pos - from));
    writer.Append(replacement);
    from = pos + pattern_length;
  }
  writer.Append(StringView(view, from));
  DCHECK_EQ(writer.out, out + new_length);
  return impl;
}

}  // namespace

String String::Replace(const StringView& pattern, const StringView& replacement) const {
  if (!impl_ || pattern.empty())
    return *this;
  // 第一遍：收集所有匹配位置，算出结果长度，从而只分配一次。
  Vector<wtf_size_t> positions;
  for (wtf_size_t pos = find(pattern); pos != kNotFound; pos = find(pattern, pos + pattern.length()))
    positions.push_back(pos);
  if (positions.empty())
    return *this;
  uint64_t new_length = static_cast<uint64_t>(length()) +
                        static_cast<uint64_t>(positions.size()) * replacement.length() -
                        static_cast<uint64_t>(positions.size()) * pattern.length();
  CHECK_LE(new_length, static_cast<uint64_t>(std::numeric_limits<wtf_size_t>::max()) / 2);
  auto n = static_cast<wtf_size_t>(new_length);
  if (Is8Bit() && replacement.Is8Bit())
    return BuildReplaced<LChar>(*this, positions, pattern.length(), replacement, n);
  return BuildReplaced<UChar>(*this, positions, pattern.length(), replacement, n);
}

String String::Remove(wtf_size_t start, wtf_size_t length) const {
  wtf_size_t total = this->length();
  if (start >= total || !length)
    return *this;
  length = std::min(length, total - start);
  StringView view(*this);
  auto build = [&](auto* out) -> String {
    using OutChar = std::remove_pointer_t<decltype(out)>;
    scoped_refptr<StringImpl> impl = StringImpl::CreateUninitialized(total - length, out);
    CharacterWriter<OutChar> writer{out};
    writer.Append(StringView(view, 0, start));
    writer.Append(StringView(view, start + length));
    return impl;
  };
  if (Is8Bit())
    return build(static_cast<LChar*>(nullptr));
  return build(static_cast<UChar*>(nullptr));
}

// ===========================================================================
// 分割
// ===========================================================================

void String::Split(const StringView& separator, bool allow_empty_entries,
                   Vector<String>& result) const {
  result.clear();
  DCHECK(!separator.empty());
  wtf_size_t start = 0;
  wtf_size_t end;
  while ((end = find(separator, start)) != kNotFound) {
    if (allow_empty_entries || end > start)
      result.push_back(Substring(start, end - start));
    start = end + separator.length();
  }
  if (allow_empty_entries || start != length())
    result.push_back(Substring(start));
}

void String::Split(UChar separator, bool allow_empty_entries, Vector<String>& result) const {
  result.clear();
  wtf_size_t start = 0;
  wtf_size_t end;
  while ((end = find(separator, start)) != kNotFound) {
    if (allow_empty_entries || end > start)
      result.push_back(Substring(start, end - start));
    start = end + 1;
  }
  if (allow_empty_entries || start != length())
    result.push_back(Substring(start));
}

// ===========================================================================
// 数字
// ===========================================================================

namespace {

template <typename UnsignedType>
String UnsignedToString(UnsignedType value, bool negative) {
  LChar buffer[24];
  LChar* end = buffer + sizeof(buffer);
  LChar* p = end;
  do {
    *--p = static_cast<LChar>('0' + value % 10);
    value /= 10;
  } while (value);
  if (negative)
    *--p = '-';
  return String(p, static_cast<wtf_size_t>(end - p));
}

template <typename SignedType>
String SignedToString(SignedType value) {
  using U = std::make_unsigned_t<SignedType>;
  // 先转成无符号再取负：避免对 INT_MIN 取负溢出（未定义行为）。
  U magnitude = value < 0 ? static_cast<U>(0) - static_cast<U>(value) : static_cast<U>(value);
  return UnsignedToString(magnitude, value < 0);
}

// 解析整数：[空白][+|-]数字+[空白]。用无符号累加并在每一步检查溢出。
template <typename IntType, typename CharType>
IntType ParseInteger(const CharType* chars, wtf_size_t length, bool* ok) {
  if (ok)
    *ok = false;
  wtf_size_t i = 0;
  while (i < length && IsASCIISpace(chars[i]))
    ++i;
  bool negative = false;
  if (i < length && (chars[i] == '+' || chars[i] == '-')) {
    negative = chars[i] == '-';
    if (negative && !std::is_signed_v<IntType>)
      return 0;
    ++i;
  }
  using U = std::make_unsigned_t<IntType>;
  U limit = negative ? static_cast<U>(std::numeric_limits<IntType>::max()) + 1
                     : static_cast<U>(std::numeric_limits<IntType>::max());
  U value = 0;
  wtf_size_t digits_start = i;
  while (i < length && IsASCIIDigit(chars[i])) {
    U digit = static_cast<U>(chars[i] - '0');
    if (value > (limit - digit) / 10)
      return 0;  // 溢出
    value = value * 10 + digit;
    ++i;
  }
  if (i == digits_start)
    return 0;  // 没有数字
  while (i < length && IsASCIISpace(chars[i]))
    ++i;
  if (i != length)
    return 0;  // 尾部有垃圾
  if (ok)
    *ok = true;
  if (negative)
    return static_cast<IntType>(static_cast<U>(0) - value);
  return static_cast<IntType>(value);
}

}  // namespace

String String::Number(int value) {
  return SignedToString(value);
}
String String::Number(unsigned value) {
  return UnsignedToString(value, false);
}
String String::Number(int64_t value) {
  return SignedToString(value);
}
String String::Number(uint64_t value) {
  return UnsignedToString(value, false);
}

String String::Number(double value) {
  if (std::isnan(value))
    return "NaN";
  if (std::isinf(value))
    return value > 0 ? "Infinity" : "-Infinity";
  if (value == 0)
    return "0";  // 包括 -0，与 JS 一致
  // C++17 std::to_chars：最短且可精确往返的表示（Ryu 算法），比 printf("%.17g") 快且短。
  char buffer[32];
  auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
  DCHECK(result.ec == std::errc());
  return String(buffer, static_cast<wtf_size_t>(result.ptr - buffer));
}

int String::ToInt(bool* ok) const {
  return StringView(*this).VisitCharacters(
      [&](const auto* chars, wtf_size_t length) { return ParseInteger<int>(chars, length, ok); });
}

unsigned String::ToUInt(bool* ok) const {
  return StringView(*this).VisitCharacters([&](const auto* chars, wtf_size_t length) {
    return ParseInteger<unsigned>(chars, length, ok);
  });
}

int64_t String::ToInt64(bool* ok) const {
  return StringView(*this).VisitCharacters([&](const auto* chars, wtf_size_t length) {
    return ParseInteger<int64_t>(chars, length, ok);
  });
}

double String::ToDouble(bool* ok) const {
  if (ok)
    *ok = false;
  String stripped = StripWhiteSpace();
  wtf_size_t length = stripped.length();
  if (!length || !stripped.ContainsOnlyASCIIOrEmpty())
    return 0;
  std::string ascii = stripped.Latin1();
  const char* begin = ascii.data();
  const char* end = begin + ascii.size();
  if (*begin == '+')
    ++begin;
  // from_chars 会接受 "inf"/"nan"；这里只接受以数字或小数点开头的形式。
  const char* first = begin + (begin < end && *begin == '-');
  if (first == end || !(IsASCIIDigit(*first) || *first == '.'))
    return 0;
  double value = 0;
  auto result = std::from_chars(begin, end, value);
  if (result.ec != std::errc() || result.ptr != end)
    return 0;
  if (ok)
    *ok = true;
  return value;
}

// ===========================================================================
// 编码
// ===========================================================================

namespace {

String FromUTF8Internal(const char* data, size_t length, bool strict) {
  if (!data)
    return String();
  CHECK_LE(length, static_cast<size_t>(std::numeric_limits<wtf_size_t>::max()));
  auto n = static_cast<wtf_size_t>(length);
  // 快路径：纯 ASCII 直接按字节构造 8 位串，跳过解码。
  if (CharactersAreAllASCII(reinterpret_cast<const LChar*>(data), n))
    return String(data, n);
  // UTF-16 单元数不会超过 UTF-8 字节数（再给截断时的 U+FFFD 留一个位置）。
  Vector<UChar> buffer(n + 1);
  const char* source = data;
  UChar* target = buffer.data();
  unicode::ConversionResult result = unicode::ConvertUTF8ToUTF16(
      &source, data + n, &target, buffer.data() + buffer.size(), nullptr, strict);
  if (result != unicode::kConversionOK) {
    if (strict || result != unicode::kSourceExhausted)
      return String();
    *target++ = unicode::kReplacementCharacter;  // 末尾被截断的序列
  }
  return StringImpl::Create8BitIfPossible(buffer.data(),
                                          static_cast<wtf_size_t>(target - buffer.data()));
}

}  // namespace

String String::FromUTF8(const char* data, size_t length) {
  return FromUTF8Internal(data, length, /*strict=*/true);
}

String String::FromUTF8(const char* data) {
  return data ? FromUTF8(data, std::strlen(data)) : String();
}

String String::FromUTF8Lenient(const char* data, size_t length) {
  return FromUTF8Internal(data, length, /*strict=*/false);
}

std::string String::Utf8() const {
  if (empty())
    return std::string();
  wtf_size_t length = this->length();
  if (Is8Bit()) {
    std::string out(static_cast<size_t>(length) * 2, '\0');
    const LChar* source = Characters8();
    char* target = out.data();
    unicode::ConvertLatin1ToUTF8(&source, source + length, &target, out.data() + out.size());
    out.resize(target - out.data());
    return out;
  }
  // 每个 UTF-16 单元最多 3 字节（代理对 2 个单元编码为 4 字节，也不超过 6）。
  std::string out(static_cast<size_t>(length) * 3, '\0');
  const UChar* source = Characters16();
  char* target = out.data();
  unicode::ConvertUTF16ToUTF8(&source, source + length, &target, out.data() + out.size(),
                              /*strict=*/false);
  out.resize(target - out.data());
  return out;
}

std::string String::Latin1() const {
  std::string out;
  out.reserve(length());
  for (wtf_size_t i = 0; i < length(); ++i) {
    UChar c = (*this)[i];
    out.push_back(c <= 0xFF ? static_cast<char>(c) : '?');
  }
  return out;
}

// ===========================================================================
// 线程
// ===========================================================================

String String::IsolatedCopy() const {
  if (!impl_ || impl_->IsStatic())
    return *this;  // 静态串本就可跨线程共享
  if (Is8Bit())
    return StringImpl::Create(Characters8(), length());
  return StringImpl::Create(Characters16(), length());
}

bool String::IsSafeToSendToAnotherThread() const {
  return !impl_ || impl_->IsStatic() || (impl_->HasOneRef() && !impl_->IsAtomic());
}

// ===========================================================================
// 比较与输出
// ===========================================================================

bool operator<(const String& a, const String& b) {
  StringView va(a);
  StringView vb(b);
  return va.VisitCharacters([&](const auto* ac, wtf_size_t al) {
    return vb.VisitCharacters([&](const auto* bc, wtf_size_t bl) {
      return std::lexicographical_compare(ac, ac + al, bc, bc + bl,
                                          [](auto x, auto y) { return UChar(x) < UChar(y); });
    });
  });
}

std::ostream& operator<<(std::ostream& out, const String& s) {
  if (s.IsNull())
    return out << "<null>";
  return out << '"' << s.Utf8() << '"';
}

}  // namespace WTF
