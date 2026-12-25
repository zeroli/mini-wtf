// WTF::String 单元测试。
#include "wtf/text/wtf_string.h"

#include <cmath>
#include <limits>

#include "check_helper.h"
#include "mini_test.h"
#include "wtf/allocator/partitions.h"
#include "wtf/hash_map.h"
#include "wtf/hash_set.h"

namespace WTF {
namespace {

String U16(std::u16string_view s) {
  return String(reinterpret_cast<const UChar*>(s.data()), static_cast<wtf_size_t>(s.size()));
}

TEST(StringTest, NullVersusEmpty) {
  String null_string;
  String empty_string("");
  EXPECT_TRUE(null_string.IsNull());
  EXPECT_TRUE(null_string.empty());
  EXPECT_FALSE(empty_string.IsNull());
  EXPECT_TRUE(empty_string.empty());
  EXPECT_FALSE(null_string == empty_string);
  EXPECT_EQ(empty_string.Impl(), StringImpl::Empty());
  EXPECT_EQ(sizeof(String), sizeof(void*));
  EXPECT_TRUE(String(static_cast<const char*>(nullptr)).IsNull());
}

TEST(StringTest, CopyIsRefCountOnly) {
  String a("hello");
  String b = a;
  EXPECT_EQ(a.Impl(), b.Impl());
  EXPECT_EQ(a.Impl()->RefCountForTesting(), 2u);
  String c = std::move(b);
  EXPECT_TRUE(b.IsNull());
  EXPECT_EQ(a.Impl()->RefCountForTesting(), 2u);
}

TEST(StringTest, CompareWithLiteral) {
  String s("abc");
  EXPECT_TRUE(s == "abc");
  EXPECT_TRUE("abc" == s);
  EXPECT_TRUE(s != "abd");
  EXPECT_TRUE(U16(u"abc") == s);
  EXPECT_TRUE(String("a") < String("b"));
  EXPECT_TRUE(String("ab") < String("abc"));
  EXPECT_FALSE(String("b") < U16(u"a"));
  EXPECT_TRUE(U16(u"z") < U16(u"\u4e2d"));
  EXPECT_TRUE(EqualIgnoringASCIICase(String("HeLLo"), String("hello")));
}

TEST(StringTest, FindChar) {
  String s("hello world");
  EXPECT_EQ(s.find('o'), 4u);
  EXPECT_EQ(s.find('o', 5), 7u);
  EXPECT_EQ(s.find('z'), kNotFound);
  EXPECT_EQ(s.find(0x4e2d), kNotFound);
  EXPECT_EQ(s.find('o', 100), kNotFound);
  EXPECT_EQ(String().find('a'), kNotFound);
  String w = U16(u"\u4e2d\u6587abc\u6587");
  EXPECT_EQ(w.find(0x6587), 1u);
  EXPECT_EQ(w.find(0x6587, 2), 5u);
  EXPECT_EQ(w.ReverseFind(0x6587), 5u);
  EXPECT_EQ(w.ReverseFind(0x6587, 4), 1u);
  EXPECT_EQ(s.ReverseFind('o'), 7u);
  EXPECT_EQ(s.ReverseFind('h'), 0u);
  EXPECT_EQ(String("").ReverseFind('a'), kNotFound);
}

TEST(StringTest, FindString) {
  String s("abcabcabd");
  EXPECT_EQ(s.find("abc"), 0u);
  EXPECT_EQ(s.find("abc", 1), 3u);
  EXPECT_EQ(s.find("abd"), 6u);
  EXPECT_EQ(s.find("abe"), kNotFound);
  EXPECT_EQ(s.find(""), 0u);
  EXPECT_EQ(s.find("", 4), 4u);
  EXPECT_EQ(s.find("abcabcabdx"), kNotFound);
  // "acb" 与 "abc" 字符和相同：滚动哈希命中但逐字比较失败。
  EXPECT_EQ(s.find("acb"), kNotFound);
  // 8 位与 16 位混合。
  String w = U16(u"xx\u4e2dabc");
  EXPECT_EQ(w.find("abc"), 3u);
  EXPECT_EQ(s.find(StringView(U16(u"cab"))), 2u);
  EXPECT_EQ(w.find(StringView(U16(u"\u4e2da"))), 2u);
  EXPECT_EQ(s.ReverseFind("abc"), 3u);
  EXPECT_EQ(s.ReverseFind("abc", 2), 0u);
  EXPECT_EQ(s.ReverseFind("zz"), kNotFound);
  EXPECT_EQ(s.FindIgnoringASCIICase("ABD"), 6u);
  EXPECT_EQ(s.FindIgnoringASCIICase("CA", 3), 5u);
  EXPECT_TRUE(s.Contains("bca"));
  EXPECT_FALSE(s.Contains('z'));
}

TEST(StringTest, StartsEndsWith) {
  String s("Hello.txt");
  EXPECT_TRUE(s.StartsWith("Hell"));
  EXPECT_TRUE(s.StartsWith('H'));
  EXPECT_FALSE(s.StartsWith("hell"));
  EXPECT_TRUE(s.StartsWithIgnoringASCIICase("hELL"));
  EXPECT_TRUE(s.EndsWith(".txt"));
  EXPECT_TRUE(s.EndsWith('t'));
  EXPECT_FALSE(s.EndsWith("Hello.txt!"));
  EXPECT_TRUE(s.StartsWith(""));
  EXPECT_FALSE(String().StartsWith('a'));
  EXPECT_TRUE(U16(u"\u4e2dx").EndsWith("x"));
}

TEST(StringTest, Substring) {
  String s("hello world");
  EXPECT_TRUE(s.Substring(6) == "world");
  EXPECT_TRUE(s.Substring(0, 5) == "hello");
  EXPECT_TRUE(s.Left(3) == "hel");
  EXPECT_TRUE(s.Right(3) == "rld");
  EXPECT_EQ(s.Right(100).Impl(), s.Impl());
  EXPECT_EQ(s.Substring(0).Impl(), s.Impl());  // 整串：不分配
  EXPECT_TRUE(s.Substring(100).empty());
}

TEST(StringTest, CaseConversionReturnsSelfWhenUnchanged) {
  String lower("already lower 123");
  EXPECT_EQ(lower.LowerASCII().Impl(), lower.Impl());
  String upper("ALREADY UPPER 123");
  EXPECT_EQ(upper.UpperASCII().Impl(), upper.Impl());
  EXPECT_TRUE(String("MiXeD").LowerASCII() == "mixed");
  EXPECT_TRUE(String("MiXeD").UpperASCII() == "MIXED");
  // 非 ASCII 字符保持不变，且保持 16 位。
  String w = U16(u"A\u00C9\u4e2d");
  String lw = w.LowerASCII();
  EXPECT_FALSE(lw.Is8Bit());
  EXPECT_TRUE(lw == U16(u"a\u00C9\u4e2d"));
  EXPECT_TRUE(String().LowerASCII().IsNull());
}

TEST(StringTest, WhiteSpace) {
  String s("  a  b \t\n c  ");
  EXPECT_TRUE(s.StripWhiteSpace() == "a  b \t\n c");
  EXPECT_TRUE(s.SimplifyWhiteSpace() == "a b c");
  String clean("a b");
  EXPECT_EQ(clean.StripWhiteSpace().Impl(), clean.Impl());
  EXPECT_EQ(clean.SimplifyWhiteSpace().Impl(), clean.Impl());
  EXPECT_TRUE(String("   ").StripWhiteSpace().empty());
  EXPECT_TRUE(String("   ").SimplifyWhiteSpace().empty());
  EXPECT_TRUE(U16(u" \u4e2d  \u6587 ").SimplifyWhiteSpace() == U16(u"\u4e2d \u6587"));
}

TEST(StringTest, ReplaceChar) {
  String s("a-b-c");
  EXPECT_TRUE(s.Replace('-', '+') == "a+b+c");
  EXPECT_EQ(s.Replace('x', '+').Impl(), s.Impl());
  String widened = s.Replace('-', 0x4e2d);
  EXPECT_FALSE(widened.Is8Bit());
  EXPECT_TRUE(widened == U16(u"a\u4e2db\u4e2dc"));
  EXPECT_TRUE(widened.Replace(0x4e2d, '-') == "a-b-c");
}

TEST(StringTest, ReplaceString) {
  String s("one two one three one");
  EXPECT_TRUE(s.Replace("one", "1") == "1 two 1 three 1");
  EXPECT_TRUE(s.Replace("one", "uno!") == "uno! two uno! three uno!");
  EXPECT_TRUE(s.Replace("one", "") == " two  three ");
  EXPECT_EQ(s.Replace("zzz", "y").Impl(), s.Impl());
  String w = s.Replace("two", StringView(U16(u"\u4e8c")));
  EXPECT_FALSE(w.Is8Bit());
  EXPECT_TRUE(w == U16(u"one \u4e8c one three one"));
  EXPECT_TRUE(String("aaaa").Replace("aa", "b") == "bb");
}

TEST(StringTest, Remove) {
  String s("abcdef");
  EXPECT_TRUE(s.Remove(1) == "acdef");
  EXPECT_TRUE(s.Remove(1, 3) == "aef");
  EXPECT_TRUE(s.Remove(4, 100) == "abcd");
  EXPECT_EQ(s.Remove(10).Impl(), s.Impl());
  EXPECT_TRUE(U16(u"a\u4e2db").Remove(1) == "ab");
}

TEST(StringTest, Split) {
  Vector<String> parts;
  String("a,b,,c,").Split(',', false, parts);
  ASSERT_EQ(parts.size(), 3u);
  EXPECT_TRUE(parts[0] == "a");
  EXPECT_TRUE(parts[1] == "b");
  EXPECT_TRUE(parts[2] == "c");

  String("a,b,,c,").Split(',', true, parts);
  ASSERT_EQ(parts.size(), 5u);
  EXPECT_TRUE(parts[2].empty());
  EXPECT_TRUE(parts[4].empty());

  String("a::b::::c").Split("::", false, parts);
  ASSERT_EQ(parts.size(), 3u);
  EXPECT_TRUE(parts[2] == "c");

  EXPECT_EQ(String("").Split(',').size(), 0u);
  EXPECT_EQ(String("abc").Split(',').size(), 1u);
}

TEST(StringTest, NumberToString) {
  EXPECT_TRUE(String::Number(0) == "0");
  EXPECT_TRUE(String::Number(-42) == "-42");
  EXPECT_TRUE(String::Number(std::numeric_limits<int>::min()) == "-2147483648");
  EXPECT_TRUE(String::Number(4294967295u) == "4294967295");
  EXPECT_TRUE(String::Number(std::numeric_limits<int64_t>::min()) == "-9223372036854775808");
  EXPECT_TRUE(String::Number(std::numeric_limits<uint64_t>::max()) == "18446744073709551615");
  EXPECT_TRUE(String::Number(0.1) == "0.1");
  EXPECT_TRUE(String::Number(1.5) == "1.5");
  EXPECT_TRUE(String::Number(-0.0) == "0");
  EXPECT_TRUE(String::Number(std::nan("")) == "NaN");
  EXPECT_TRUE(String::Number(-HUGE_VAL) == "-Infinity");
}

TEST(StringTest, StringToInt) {
  bool ok = false;
  EXPECT_EQ(String("123").ToInt(&ok), 123);
  EXPECT_TRUE(ok);
  EXPECT_EQ(String("  -45 ").ToInt(&ok), -45);
  EXPECT_TRUE(ok);
  EXPECT_EQ(String("+7").ToInt(&ok), 7);
  EXPECT_TRUE(ok);
  EXPECT_EQ(String("-2147483648").ToInt(&ok), std::numeric_limits<int>::min());
  EXPECT_TRUE(ok);
  EXPECT_EQ(String("2147483648").ToInt(&ok), 0);
  EXPECT_FALSE(ok);
  EXPECT_EQ(String("12a").ToInt(&ok), 0);
  EXPECT_FALSE(ok);
  EXPECT_EQ(String("").ToInt(&ok), 0);
  EXPECT_FALSE(ok);
  EXPECT_EQ(String("-").ToInt(&ok), 0);
  EXPECT_FALSE(ok);
  EXPECT_EQ(String("-1").ToUInt(&ok), 0u);
  EXPECT_FALSE(ok);
  EXPECT_EQ(String("4294967295").ToUInt(&ok), 4294967295u);
  EXPECT_TRUE(ok);
  EXPECT_EQ(String("-9223372036854775808").ToInt64(&ok), std::numeric_limits<int64_t>::min());
  EXPECT_TRUE(ok);
  EXPECT_EQ(U16(u"\u0661").ToInt(&ok), 0);  // 阿拉伯数字不算 ASCII 数字
  EXPECT_FALSE(ok);
}

TEST(StringTest, StringToDouble) {
  bool ok = false;
  EXPECT_EQ(String(" 1.25 ").ToDouble(&ok), 1.25);
  EXPECT_TRUE(ok);
  EXPECT_EQ(String("-1e3").ToDouble(&ok), -1000.0);
  EXPECT_TRUE(ok);
  EXPECT_EQ(String(".5").ToDouble(&ok), 0.5);
  EXPECT_TRUE(ok);
  String("inf").ToDouble(&ok);
  EXPECT_FALSE(ok);
  String("1.5x").ToDouble(&ok);
  EXPECT_FALSE(ok);
  // 最短表示能精确往返。
  for (double d : {0.1, 1.0 / 3, 123456.789, 1e-300, 6.02214076e23}) {
    EXPECT_EQ(String::Number(d).ToDouble(&ok), d);
    EXPECT_TRUE(ok);
  }
}

TEST(StringTest, FromUTF8) {
  String ascii = String::FromUTF8("hello");
  EXPECT_TRUE(ascii.Is8Bit());
  EXPECT_TRUE(ascii == "hello");

  // "café"：é 在 Latin-1 范围内，结果收窄为 8 位。
  String latin = String::FromUTF8("caf\xC3\xA9");
  EXPECT_TRUE(latin.Is8Bit());
  EXPECT_EQ(latin.length(), 4u);
  EXPECT_EQ(latin[3], 0xE9);

  // "中文" + emoji（代理对）。
  String cjk = String::FromUTF8("\xE4\xB8\xAD\xE6\x96\x87\xF0\x9F\x98\x80");
  EXPECT_FALSE(cjk.Is8Bit());
  EXPECT_TRUE(cjk == U16(u"\u4e2d\u6587\U0001F600"));
  EXPECT_EQ(cjk.length(), 4u);

  EXPECT_TRUE(String::FromUTF8("\xC3").IsNull());      // 截断
  EXPECT_TRUE(String::FromUTF8("a\xFFz").IsNull());    // 非法字节
  EXPECT_TRUE(String::FromUTF8(nullptr).IsNull());
  EXPECT_FALSE(String::FromUTF8("").IsNull());

  String lenient = String::FromUTF8Lenient("a\xFFz", 3);
  EXPECT_TRUE(lenient == U16(u"a\uFFFDz"));
  String truncated = String::FromUTF8Lenient("ab\xE4\xB8", 4);
  EXPECT_TRUE(truncated == U16(u"ab\uFFFD"));
}

TEST(StringTest, Utf8RoundTrip) {
  std::string text = "Hi \xC3\xA9 \xE4\xB8\xAD \xF0\x9F\x98\x80";
  String s = String::FromUTF8(text);
  EXPECT_EQ(s.Utf8(), text);
  EXPECT_EQ(String::FromUTF8("caf\xC3\xA9").Utf8(), std::string("caf\xC3\xA9"));
  EXPECT_EQ(String().Utf8(), std::string());
  // 孤立代理编码为 U+FFFD。
  EXPECT_EQ(U16(u"a\xD800").Utf8(), std::string("a\xEF\xBF\xBD"));
  EXPECT_EQ(U16(u"a\u4e2d").Latin1(), std::string("a?"));
}

TEST(StringTest, IsolatedCopy) {
  String s("thread");
  String copy = s.IsolatedCopy();
  EXPECT_NE(copy.Impl(), s.Impl());
  EXPECT_TRUE(copy == s);
  EXPECT_TRUE(copy.IsSafeToSendToAnotherThread());
  String shared = copy;
  EXPECT_FALSE(copy.IsSafeToSendToAnotherThread());
  String empty("");
  EXPECT_EQ(empty.IsolatedCopy().Impl(), empty.Impl());  // 静态串无需拷贝
  EXPECT_TRUE(empty.IsSafeToSendToAnotherThread());
  EXPECT_TRUE(String().IsSafeToSendToAnotherThread());
}

TEST(StringTest, AsHashKey) {
  HashMap<String, int> map;
  map.insert("one", 1);
  map.insert("two", 2);
  map.Set(U16(u"one"), 11);  // 16 位与 8 位同内容视为同一键
  EXPECT_EQ(map.size(), 2u);
  EXPECT_EQ(map.at("one"), 11);
  EXPECT_EQ(map.at("three"), 0);
  map.erase("two");
  EXPECT_FALSE(map.Contains("two"));

  HashSet<String> set;
  for (int i = 0; i < 1000; ++i)
    set.insert(String::Number(i));
  EXPECT_EQ(set.size(), 1000u);
  for (int i = 0; i < 1000; i += 2)
    set.erase(String::Number(i));
  EXPECT_EQ(set.size(), 500u);
  EXPECT_TRUE(set.Contains("999"));
  EXPECT_FALSE(set.Contains("998"));
}

TEST(StringTest, NoLeaks) {
  auto count = [] { return Partitions::BufferPartition()->GetStats().allocation_count; };
  size_t before = count();
  {
    String s = String::FromUTF8("\xE4\xB8\xAD hello world");
    Vector<String> parts;
    s.Split(' ', false, parts);
    String r = s.Replace("o", "0").UpperASCII().SimplifyWhiteSpace();
    HashMap<String, int> map;
    for (const String& p : parts)
      map.Set(p, 1);
  }
  EXPECT_EQ(count(), before);
}

}  // namespace
}  // namespace WTF
