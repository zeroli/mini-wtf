// StringBuilder 单元测试。
#include "wtf/text/string_builder.h"

#include <cstdint>
#include <limits>
#include <string>

#include "check_helper.h"
#include "mini_test.h"
#include "wtf/allocator/partitions.h"

namespace WTF {
namespace {

size_t AllocationCount() {
  return Partitions::BufferPartition()->GetStats().allocation_count;
}

String U16(std::u16string_view s) {
  return String(reinterpret_cast<const UChar*>(s.data()), static_cast<wtf_size_t>(s.size()));
}

TEST(StringBuilderTest, EmptyBuilderYieldsEmptyNotNull) {
  StringBuilder sb;
  EXPECT_TRUE(sb.empty());
  EXPECT_EQ(sb.length(), 0u);
  EXPECT_TRUE(sb.Is8Bit());
  EXPECT_EQ(sb.Capacity(), 0u);
  String s = sb.ToString();
  EXPECT_FALSE(s.IsNull());
  EXPECT_TRUE(s.empty());
  EXPECT_TRUE(sb.ToAtomicString() == EmptyAtom());
  EXPECT_TRUE(sb.View().empty());
}

TEST(StringBuilderTest, SingleStringIsShared) {
  String original = String::FromUTF8("shared-content");
  StringBuilder sb;
  sb.Append(original);
  EXPECT_EQ(sb.Capacity(), 0u);  // 没有建缓冲区
  EXPECT_EQ(sb.ToString().Impl(), original.Impl());
  EXPECT_EQ(sb[0], static_cast<UChar>('s'));
  // 再追加时才把内容拷进缓冲区
  sb.Append("!");
  String result = sb.ToString();
  EXPECT_NE(result.Impl(), original.Impl());
  EXPECT_TRUE(result == "shared-content!");
  EXPECT_TRUE(original == "shared-content");
}

TEST(StringBuilderTest, AppendingEmptyStringKeepsFastPath) {
  String original("abc");
  StringBuilder sb;
  sb.Append(String());
  sb.Append(String(""));
  sb.Append(original);
  sb.Append(String(""));
  sb.Append(StringView());
  EXPECT_EQ(sb.ToString().Impl(), original.Impl());
}

TEST(StringBuilderTest, AppendVariousTypes) {
  static const LChar kL[] = {'x', 'y'};
  StringBuilder sb;
  sb.Append("a");
  sb.Append('b');
  sb.Append(static_cast<LChar>('c'));
  sb.Append(static_cast<UChar>('d'));
  sb.Append("efg", 2);
  sb.Append(kL, 2);
  sb.Append(AtomicString("Z"));
  sb.Append(StringView("..hi..", 2, 2));
  EXPECT_TRUE(sb.Is8Bit());
  EXPECT_TRUE(sb.ToString() == "abcdefxyZhi");
  EXPECT_EQ(sb.length(), 11u);
}

TEST(StringBuilderTest, ShortStringsStayInInlineBuffer) {
  StringBuilder warm;  // 让分区等惰性结构先初始化
  warm.Append("warm");
  warm.Append("up");
  size_t before = AllocationCount();
  {
    StringBuilder sb;
    sb.Append("hello");
    sb.Append(' ');
    sb.Append("world");
    sb.AppendNumber(42);
    EXPECT_EQ(sb.length(), 13u);
    EXPECT_EQ(AllocationCount(), before);  // 13 <= 16：完全在内联缓冲区里
    sb.Append("--more-than-16");
    EXPECT_EQ(AllocationCount(), before + 1);  // 超出后才上堆
  }
  EXPECT_EQ(AllocationCount(), before);
}

TEST(StringBuilderTest, UpgradeTo16BitOnWideChar) {
  StringBuilder sb;
  sb.Append("ab");
  sb.Append(static_cast<UChar>(0xE9));  // é：仍在 Latin-1 范围
  EXPECT_TRUE(sb.Is8Bit());
  sb.Append(static_cast<UChar>(0x4E2D));  // 中
  EXPECT_FALSE(sb.Is8Bit());
  sb.Append("cd");
  sb.Append(static_cast<LChar>('e'));
  String s = sb.ToString();
  EXPECT_FALSE(s.Is8Bit());
  EXPECT_TRUE(s == U16(u"ab\u00e9\u4e2dcde"));
}

TEST(StringBuilderTest, UpgradeTo16BitOnWideView) {
  StringBuilder sb;
  sb.Append("x");
  sb.Append(U16(u"\u4e2d\u6587"));
  EXPECT_FALSE(sb.Is8Bit());
  EXPECT_TRUE(sb.ToString() == U16(u"x\u4e2d\u6587"));

  // 只追加过一个 16 位 String：快路径保持 16 位，之后的 8 位追加按 16 位存放
  StringBuilder sb2;
  sb2.Append(U16(u"\u4e2d"));
  EXPECT_FALSE(sb2.Is8Bit());
  sb2.Append("ok");
  EXPECT_TRUE(sb2.ToString() == U16(u"\u4e2dok"));
}

TEST(StringBuilderTest, ToStringIsCachedAndInvalidated) {
  StringBuilder sb;
  sb.Append("cache");
  sb.Append("d");
  String a = sb.ToString();
  String b = sb.ToString();
  EXPECT_EQ(a.Impl(), b.Impl());
  sb.Append("!");
  String c = sb.ToString();
  EXPECT_NE(c.Impl(), a.Impl());
  EXPECT_TRUE(a == "cached");
  EXPECT_TRUE(c == "cached!");
}

TEST(StringBuilderTest, ReleaseStringClears) {
  StringBuilder sb;
  sb.Append(U16(u"\u4e2d"));
  sb.Append("abc");
  String s = sb.ReleaseString();
  EXPECT_TRUE(s == U16(u"\u4e2dabc"));
  EXPECT_TRUE(sb.empty());
  EXPECT_TRUE(sb.Is8Bit());
  EXPECT_EQ(sb.Capacity(), 0u);
  sb.Append("again");
  EXPECT_TRUE(sb.ToString() == "again");
}

TEST(StringBuilderTest, AppendNumberMatchesStringNumber) {
  StringBuilder sb;
  sb.AppendNumber(std::numeric_limits<int>::min());
  sb.Append(',');
  sb.AppendNumber(0u);
  sb.Append(',');
  sb.AppendNumber(std::numeric_limits<int64_t>::min());
  sb.Append(',');
  sb.AppendNumber(std::numeric_limits<uint64_t>::max());
  sb.Append(',');
  sb.AppendNumber(0.5);
  sb.Append(',');
  sb.AppendNumber(-0.0);
  sb.Append(',');
  sb.AppendNumber(std::numeric_limits<double>::infinity());
  EXPECT_TRUE(sb.ToString() ==
              "-2147483648,0,-9223372036854775808,18446744073709551615,0.5,0,Infinity");

  StringBuilder sb2;
  sb2.AppendNumber(1.0 / 3);
  EXPECT_TRUE(sb2.ToString() == String::Number(1.0 / 3));
  StringBuilder sb3;
  sb3.AppendNumber(std::numeric_limits<double>::quiet_NaN());
  EXPECT_TRUE(sb3.ToString() == "NaN");
}

TEST(StringBuilderTest, AppendCodePoint) {
  StringBuilder sb;
  sb.AppendCodePoint('A');
  EXPECT_TRUE(sb.Is8Bit());
  sb.AppendCodePoint(0x1F600);  // 😀：代理对
  EXPECT_FALSE(sb.Is8Bit());
  EXPECT_EQ(sb.length(), 3u);
  EXPECT_TRUE(sb.ToString() == U16(u"A\U0001F600"));
}

TEST(StringBuilderTest, ResizeShrinks) {
  StringBuilder sb;
  sb.Append(String("fast-path"));
  sb.Resize(4);
  EXPECT_TRUE(sb.ToString() == "fast");
  sb.Append("er!");
  sb.Resize(6);
  EXPECT_TRUE(sb.ToString() == "faster");
  sb.Resize(6);
  EXPECT_TRUE(sb.ToString() == "faster");
  EXPECT_CHECK_DEATH(sb.Resize(7));
}

TEST(StringBuilderTest, ReserveCapacity) {
  StringBuilder sb;
  sb.ReserveCapacity(100);
  EXPECT_GE(sb.Capacity(), 100u);
  EXPECT_TRUE(sb.Is8Bit());
  sb.Append("abc");
  EXPECT_TRUE(sb.ToString() == "abc");

  StringBuilder sb16;
  sb16.Append(String("pre"));
  sb16.Reserve16BitCapacity(50);
  EXPECT_FALSE(sb16.Is8Bit());
  EXPECT_GE(sb16.Capacity(), 50u);
  sb16.Append(static_cast<UChar>(0x4E2D));
  EXPECT_TRUE(sb16.ToString() == U16(u"pre\u4e2d"));
}

TEST(StringBuilderTest, Substring) {
  StringBuilder sb;
  sb.Append(String("hello world"));
  EXPECT_TRUE(sb.Substring(6, 5) == "world");
  EXPECT_TRUE(sb.Substring(6, 100) == "world");
  EXPECT_TRUE(sb.Substring(20, 1).empty());
  sb.Append(U16(u"\u4e2d"));
  EXPECT_TRUE(sb.Substring(10, 2) == U16(u"d\u4e2d"));
}

TEST(StringBuilderTest, ToAtomicString) {
  StringBuilder sb;
  sb.Append("data-");
  sb.Append("attr");
  AtomicString a = sb.ToAtomicString();
  EXPECT_EQ(a.Impl(), AtomicString("data-attr").Impl());

  String s = String::FromUTF8("atomize-me-zero-copy");
  StringBuilder sb2;
  sb2.Append(s);
  AtomicString b = sb2.ToAtomicString();
  EXPECT_EQ(b.Impl(), s.Impl());  // 快路径：直接把同一个 StringImpl 放进表
}

TEST(StringBuilderTest, AppendBuilderAndSelf) {
  StringBuilder a;
  a.Append(String("abc"));
  StringBuilder b;
  b.Append(a);
  EXPECT_EQ(b.ToString().Impl(), a.ToString().Impl());
  a.Append("def");
  b.Append(a);
  EXPECT_TRUE(b.ToString() == "abcabcdef");

  // 自引用：源数据就在 builder 的 string_ 中
  StringBuilder self;
  self.Append(String::FromUTF8("self"));
  self.Append(self.View());
  EXPECT_TRUE(self.ToString() == "selfself");
  // 自引用：源数据在缓冲区里，追加会触发扩容
  for (int i = 0; i < 4; ++i)
    self.Append(self.View());
  EXPECT_EQ(self.length(), 128u);
  EXPECT_TRUE(self.Substring(120, 8) == "selfself");
}

TEST(StringBuilderTest, LargeAppendLoop) {
  std::string expected;
  StringBuilder sb;
  for (int i = 0; i < 10000; ++i) {
    sb.AppendNumber(i);
    sb.Append(';');
    expected += std::to_string(i);
    expected += ';';
  }
  EXPECT_EQ(sb.length(), static_cast<wtf_size_t>(expected.size()));
  EXPECT_TRUE(sb.ToString() == String(expected.data(), static_cast<wtf_size_t>(expected.size())));
}

TEST(StringBuilderTest, NoLeaks) {
  StringBuilder warm;
  warm.Append(U16(u"\u4e2d"));
  warm.ToString();
  size_t before = AllocationCount();
  {
    StringBuilder sb;
    for (int i = 0; i < 100; ++i)
      sb.Append("0123456789");
    sb.Append(static_cast<UChar>(0x4E2D));
    String s = sb.ToString();
    sb.Append("x");
    String t = sb.ReleaseString();
    StringBuilder sb2;
    sb2.Append(t);
    sb2.Resize(10);
  }
  EXPECT_EQ(AllocationCount(), before);
}

}  // namespace
}  // namespace WTF
