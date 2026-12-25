#include <cctype>
#include <cstring>
#include <string>
#include <vector>

#include "check_helper.h"
#include "mini_test.h"
#include "wtf/text/ascii_ctype.h"
#include "wtf/text/ascii_fast_path.h"
#include "wtf/text/string_hasher.h"
#include "wtf/text/unicode.h"
#include "wtf/text/utf8.h"

using namespace WTF::unicode;

namespace {

// 编译期可用
static_assert(WTF::IsASCIIAlpha('q'));
static_assert(WTF::ToASCIILower('Q') == 'q');
static_assert(WTF::ToASCIIHexValue('f') == 15);
static_assert(WTF::kASCIICaseFoldTable.data['Z'] == 'z');
static_assert(ToSupplementary(0xD83D, 0xDE00) == 0x1F600);

std::u16string Utf8ToUtf16(const std::string& in, ConversionResult* result = nullptr,
                           bool* all_ascii = nullptr, bool strict = false) {
  std::u16string out(in.size() * 2 + 1, u'\0');
  const char* src = in.data();
  UChar* dst = out.data();
  ConversionResult r =
      ConvertUTF8ToUTF16(&src, in.data() + in.size(), &dst, out.data() + out.size(), all_ascii, strict);
  if (result)
    *result = r;
  out.resize(dst - out.data());
  return out;
}

std::string Utf16ToUtf8(const std::u16string& in, ConversionResult* result = nullptr,
                        bool strict = false) {
  std::string out(in.size() * 3 + 1, '\0');
  const UChar* src = in.data();
  char* dst = out.data();
  ConversionResult r = ConvertUTF16ToUTF8(&src, in.data() + in.size(), &dst, out.data() + out.size(), strict);
  if (result)
    *result = r;
  out.resize(dst - out.data());
  return out;
}

}  // namespace

TEST(ASCIICType, MatchesClassicLocaleForAllBytes) {
  for (int c = 0; c < 256; ++c) {
    bool ascii = c < 0x80;
    EXPECT_EQ(WTF::IsASCII(c), ascii);
    // <cctype> 在 "C" locale 下对 ASCII 范围是权威参照；非 ASCII 字节一律为 false。
    EXPECT_EQ(WTF::IsASCIIAlpha(c), ascii && std::isalpha(c) != 0);
    EXPECT_EQ(WTF::IsASCIIDigit(c), ascii && std::isdigit(c) != 0);
    EXPECT_EQ(WTF::IsASCIIHexDigit(c), ascii && std::isxdigit(c) != 0);
    EXPECT_EQ(WTF::IsASCIISpace(c), ascii && std::isspace(c) != 0);
    EXPECT_EQ(WTF::IsASCIIUpper(c), ascii && std::isupper(c) != 0);
    EXPECT_EQ(WTF::IsASCIILower(c), ascii && std::islower(c) != 0);
    EXPECT_EQ(WTF::IsASCIIPrintable(c), ascii && std::isprint(c) != 0);
    EXPECT_EQ(WTF::ToASCIILower(c), ascii ? std::tolower(c) : c);
    EXPECT_EQ(WTF::ToASCIIUpper(c), ascii ? std::toupper(c) : c);
    EXPECT_EQ(WTF::ToASCIILowerByTable(static_cast<LChar>(c)), WTF::ToASCIILower(static_cast<LChar>(c)));
  }
}

TEST(ASCIICType, WideCharactersAreNotFolded) {
  // U+0130（土耳其带点大写 I）和 U+00C0（À）都不是 ASCII，不能被"顺手"转换。
  EXPECT_EQ(WTF::ToASCIILower(static_cast<UChar>(0x130)), 0x130);
  EXPECT_EQ(WTF::ToASCIILower(static_cast<UChar>(0xC0)), 0xC0);
  EXPECT_EQ(WTF::ToASCIIUpper(static_cast<UChar32>(0x1F600)), 0x1F600);
  // 0x141 & ~0x20 == 0x121 —— 若实现只看低位就会出错
  EXPECT_FALSE(WTF::IsASCIIAlpha(static_cast<UChar>(0x141)));
  EXPECT_TRUE(WTF::IsASCIIAlphaCaselessEqual('X', 'x'));
  EXPECT_FALSE(WTF::IsASCIIAlphaCaselessEqual('y', 'x'));
}

TEST(ASCIICType, HexHelpers) {
  EXPECT_EQ(WTF::ToASCIIHexValue('0'), 0);
  EXPECT_EQ(WTF::ToASCIIHexValue('9'), 9);
  EXPECT_EQ(WTF::ToASCIIHexValue('a'), 10);
  EXPECT_EQ(WTF::ToASCIIHexValue('F'), 15);
  EXPECT_EQ(WTF::ToASCIIHexValue('7', 'f'), 0x7F);
  EXPECT_EQ(WTF::LowerNibbleToASCIIHexDigit(0xAB), 'B');
  EXPECT_EQ(WTF::UpperNibbleToASCIIHexDigit(0xAB), 'A');
  EXPECT_EQ(WTF::LowerNibbleToLowerASCIIHexDigit(0xAB), 'b');
}

// 遍历所有对齐偏移、长度、非 ASCII 字符位置，确保前导/主体/尾部三段都覆盖到。
template <typename CharType>
void CheckAllASCIIExhaustive(CharType non_ascii) {
  alignas(16) CharType buffer[64];
  for (size_t offset = 0; offset < 8; ++offset) {
    for (size_t length = 0; length + offset <= 48; ++length) {
      CharType* chars = buffer + offset;
      for (size_t i = 0; i < length; ++i)
        chars[i] = static_cast<CharType>('a' + i % 26);
      chars[length] = non_ascii;  // 紧邻末尾的哨兵，不应被读入
      ASSERT_TRUE(WTF::CharactersAreAllASCII(chars, length));
      for (size_t bad = 0; bad < length; ++bad) {
        chars[bad] = non_ascii;
        ASSERT_FALSE(WTF::CharactersAreAllASCII(chars, length));
        chars[bad] = 'x';
      }
    }
  }
}

TEST(ASCIIFastPath, CharactersAreAllASCII) {
  CheckAllASCIIExhaustive<LChar>(0x80);
  CheckAllASCIIExhaustive<LChar>(0xFF);
  CheckAllASCIIExhaustive<UChar>(0x80);
  CheckAllASCIIExhaustive<UChar>(0x100);  // 低字节为 0，只有高字节非零
  CheckAllASCIIExhaustive<UChar>(0xD83D);
}

TEST(ASCIIFastPath, CopyLCharsFromUCharSource) {
  const UChar src[] = {'h', 0xE9, 'l', 0xFF, 'o'};
  LChar dst[5];
  WTF::CopyLCharsFromUCharSource(dst, src, 5);
  EXPECT_EQ(dst[1], 0xE9);
  EXPECT_EQ(dst[3], 0xFF);
  EXPECT_EQ(dst[4], 'o');
}

TEST(Unicode, SurrogateHelpers) {
  for (UChar32 c : {0x10000, 0x1F600, 0x10FFFF, 0x2A6D6}) {
    UChar lead = LeadSurrogate(c);
    UChar trail = TrailSurrogate(c);
    EXPECT_TRUE(IsLeadSurrogate(lead));
    EXPECT_TRUE(IsTrailSurrogate(trail));
    EXPECT_EQ(ToSupplementary(lead, trail), c);
    EXPECT_EQ(UTF16Length(c), 2);
  }
  EXPECT_EQ(LeadSurrogate(0x1F600), 0xD83D);
  EXPECT_EQ(TrailSurrogate(0x1F600), 0xDE00);
  EXPECT_TRUE(IsSurrogate(0xDFFF));
  EXPECT_FALSE(IsSurrogate(0xE000));
  EXPECT_FALSE(IsScalarValue(0xD800));
  EXPECT_FALSE(IsScalarValue(0x110000));
  EXPECT_EQ(UTF8Length(0x7F), 1);
  EXPECT_EQ(UTF8Length(0x7FF), 2);
  EXPECT_EQ(UTF8Length(0xFFFF), 3);
  EXPECT_EQ(UTF8Length(0x10000), 4);
}

TEST(UTF8, DecodeValidMultiByte) {
  bool all_ascii = true;
  ConversionResult r;
  // a, é(2), €(3), 😀(4)
  std::u16string s = Utf8ToUtf16("a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80", &r, &all_ascii, true);
  EXPECT_EQ(r, kConversionOK);
  EXPECT_FALSE(all_ascii);
  EXPECT_TRUE(s == (std::u16string{u'a', 0xE9, 0x20AC, 0xD83D, 0xDE00}));

  Utf8ToUtf16("plain ascii", &r, &all_ascii, true);
  EXPECT_EQ(r, kConversionOK);
  EXPECT_TRUE(all_ascii);
}

TEST(UTF8, StrictRejectsIllegalSequences) {
  const char* cases[] = {
      "\xC0\x80",          // 过长编码的 NUL
      "\xC1\xBF",          // 过长
      "\xE0\x80\x80",      // 过长 3 字节
      "\xED\xA0\x80",      // 编码了代理 U+D800
      "\xF0\x80\x80\x80",  // 过长 4 字节
      "\xF4\x90\x80\x80",  // U+110000 越界
      "\xF5\x80\x80\x80",  // 非法首字节
      "\x80",              // 孤立续字节
      "\xE2\x28\xA1",      // 续字节位置是 ASCII
  };
  for (const char* c : cases) {
    ConversionResult r;
    std::u16string out = Utf8ToUtf16(std::string("ok") + c, &r, nullptr, /*strict=*/true);
    EXPECT_EQ(r, kSourceIllegal);
    EXPECT_TRUE(out == u"ok");  // 非法序列之前的内容已经输出
  }
}

TEST(UTF8, LenientUsesMaximalSubpartReplacement) {
  // F0 9F 98 是 😀 缺最后一字节，后面紧跟 'b'：整体替换为一个 U+FFFD，'b' 不被吞掉。
  EXPECT_TRUE(Utf8ToUtf16("a\xF0\x9F\x98" "b") == (std::u16string{u'a', 0xFFFD, u'b'}));
  // E0 80：E0 后合法范围是 A0..BF，80 不合格 → E0 单独一个 FFFD，80 再一个 FFFD。
  EXPECT_TRUE(Utf8ToUtf16("\xE0\x80") == (std::u16string{0xFFFD, 0xFFFD}));
  // ED A0 80（代理）→ 三个 FFFD
  EXPECT_TRUE(Utf8ToUtf16("\xED\xA0\x80") == (std::u16string{0xFFFD, 0xFFFD, 0xFFFD}));
  EXPECT_TRUE(Utf8ToUtf16("\xFF" "x") == (std::u16string{0xFFFD, u'x'}));
}

TEST(UTF8, TruncatedInputReportsSourceExhausted) {
  std::string in = "ab\xE2\x82";  // € 少一个字节
  std::u16string out(8, u'\0');
  const char* src = in.data();
  UChar* dst = out.data();
  EXPECT_EQ(ConvertUTF8ToUTF16(&src, in.data() + in.size(), &dst, out.data() + out.size()),
            kSourceExhausted);
  EXPECT_EQ(src, in.data() + 2);  // 回退到不完整序列的起点，便于流式补齐
  EXPECT_EQ(dst - out.data(), 2);
}

TEST(UTF8, TargetExhaustedDoesNotWritePartialCharacter) {
  std::string in = "x\xF0\x9F\x98\x80";
  UChar out[2];
  const char* src = in.data();
  UChar* dst = out;
  EXPECT_EQ(ConvertUTF8ToUTF16(&src, in.data() + in.size(), &dst, out + 2), kTargetExhausted);
  EXPECT_EQ(dst - out, 1);       // 只写了 'x'，代理对不会只写一半
  EXPECT_EQ(src, in.data() + 1);
}

TEST(UTF8, EncodeUTF16AndLatin1) {
  ConversionResult r;
  EXPECT_EQ(Utf16ToUtf8(u"a\u00E9\u20AC\U0001F600", &r, true), "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80");
  EXPECT_EQ(r, kConversionOK);

  // 孤立代理
  std::u16string lone_trail{u'a', 0xDC00, u'b'};
  Utf16ToUtf8(lone_trail, &r, /*strict=*/true);
  EXPECT_EQ(r, kSourceIllegal);
  EXPECT_EQ(Utf16ToUtf8(lone_trail), "a\xEF\xBF\xBD" "b");
  std::u16string lead_at_end{u'a', 0xD83D};
  EXPECT_EQ(Utf16ToUtf8(lead_at_end, &r, /*strict=*/true), "a");
  EXPECT_EQ(r, kSourceExhausted);
  EXPECT_EQ(Utf16ToUtf8(lead_at_end), "a\xEF\xBF\xBD");

  const LChar latin1[] = {'c', 'a', 'f', 0xE9};
  char out[8];
  const LChar* src = latin1;
  char* dst = out;
  EXPECT_EQ(ConvertLatin1ToUTF8(&src, latin1 + 4, &dst, out + 8), kConversionOK);
  EXPECT_EQ(std::string(out, dst), "caf\xC3\xA9");
  src = latin1;
  dst = out;
  EXPECT_EQ(ConvertLatin1ToUTF8(&src, latin1 + 4, &dst, out + 4), kTargetExhausted);
  EXPECT_EQ(src, latin1 + 3);
}

TEST(UTF8, RoundTripAllScalarValues) {
  std::u16string utf16;
  for (UChar32 c = 0; c <= kMaxCodePoint; c += (c < 0x800 ? 1 : 37)) {
    if (IsSurrogate(c))
      continue;
    if (IsBMP(c)) {
      utf16.push_back(static_cast<char16_t>(c));
    } else {
      utf16.push_back(LeadSurrogate(c));
      utf16.push_back(TrailSurrogate(c));
    }
  }
  ConversionResult r1, r2;
  std::string utf8 = Utf16ToUtf8(utf16, &r1, true);
  std::u16string back = Utf8ToUtf16(utf8, &r2, nullptr, true);
  EXPECT_EQ(r1, kConversionOK);
  EXPECT_EQ(r2, kConversionOK);
  EXPECT_TRUE(back == utf16);
}

TEST(UTF8, HashAndLengthWithoutConversion) {
  std::string utf8 = "h\xC3\xA9llo \xF0\x9F\x98\x80";
  std::u16string utf16 = Utf8ToUtf16(utf8);
  unsigned data_length = 0, utf16_length = 0;
  unsigned hash = CalculateStringHashAndLengthFromUTF8MaskingTop8Bits(
      utf8.data(), utf8.data() + utf8.size(), data_length, utf16_length);
  EXPECT_EQ(data_length, utf8.size());
  EXPECT_EQ(utf16_length, utf16.size());
  EXPECT_EQ(hash, WTF::StringHasher::ComputeHashAndMaskTop8Bits(
                      utf16.data(), static_cast<unsigned>(utf16.size())));

  // 纯 ASCII：与 8 位字符串的哈希一致（AtomicString 可用 UTF-8 直接命中 8 位串）
  const char* ascii = "atomic";
  hash = CalculateStringHashAndLengthFromUTF8MaskingTop8Bits(ascii, ascii + 6, data_length, utf16_length);
  EXPECT_EQ(hash, WTF::StringHasher::ComputeHashAndMaskTop8Bits(
                      reinterpret_cast<const LChar*>(ascii), 6u));

  const char* bad = "a\xC0\x80";
  EXPECT_EQ(CalculateStringHashAndLengthFromUTF8MaskingTop8Bits(bad, bad + 3, data_length, utf16_length), 0u);
}

TEST(UTF8, EqualWithUTF8) {
  std::u16string s = u"x\u00E9\U0001F600";
  std::string u = "x\xC3\xA9\xF0\x9F\x98\x80";
  EXPECT_TRUE(EqualUTF16WithUTF8(s.data(), s.data() + s.size(), u.data(), u.data() + u.size()));
  EXPECT_FALSE(EqualUTF16WithUTF8(s.data(), s.data() + s.size() - 1, u.data(), u.data() + u.size()));
  EXPECT_FALSE(EqualUTF16WithUTF8(s.data(), s.data() + s.size(), u.data(), u.data() + 3));

  const LChar latin1[] = {'x', 0xE9};
  EXPECT_TRUE(EqualLatin1WithUTF8(latin1, latin1 + 2, u.data(), u.data() + 3));
  EXPECT_FALSE(EqualLatin1WithUTF8(latin1, latin1 + 2, u.data(), u.data() + u.size()));
  EXPECT_FALSE(EqualLatin1WithUTF8(latin1, latin1 + 2, "x\xC3", "x\xC3" + 2));  // 非法 UTF-8
}
