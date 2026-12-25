#include <atomic>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "check_helper.h"
#include "mini_test.h"
#include "wtf/allocator/partitions.h"
#include "wtf/text/string_impl.h"
#include "wtf/text/string_view.h"

namespace {

size_t LiveBufferAllocations() {
  return WTF::Partitions::BufferPartition()->GetStats().allocation_count;
}

scoped_refptr<StringImpl> Make8(const char* s) {
  return StringImpl::Create(s, static_cast<wtf_size_t>(std::strlen(s)));
}

scoped_refptr<StringImpl> Make16(const char16_t* s) {
  return StringImpl::Create(s, static_cast<wtf_size_t>(std::char_traits<char16_t>::length(s)));
}

}  // namespace

TEST(StringImpl, LayoutIsHeaderPlusTrailingCharacters) {
  EXPECT_EQ(sizeof(StringImpl), 12u);
  size_t before = LiveBufferAllocations();
  {
    auto s = Make8("hello");
    EXPECT_EQ(LiveBufferAllocations(), before + 1);  // 头部与字符只有一次分配
    EXPECT_EQ(reinterpret_cast<const void*>(s->Characters8()),
              reinterpret_cast<const void*>(s.get() + 1));
    EXPECT_EQ(s->SizeInBytesForTesting(), 12u + 5u);
    auto w = Make16(u"hello");
    EXPECT_EQ(w->SizeInBytesForTesting(), 12u + 10u);
  }
  EXPECT_EQ(LiveBufferAllocations(), before);
}

TEST(StringImpl, CreateAndAccess) {
  auto s = Make8("abc");
  EXPECT_TRUE(s->Is8Bit());
  EXPECT_EQ(s->length(), 3u);
  EXPECT_EQ((*s)[1], u'b');
  EXPECT_TRUE(s->HasOneRef());

  auto w = Make16(u"\u4F60\u597D");  // 你好
  EXPECT_FALSE(w->Is8Bit());
  EXPECT_EQ(w->length(), 2u);
  EXPECT_EQ((*w)[0], 0x4F60);

  UChar* data;
  auto u = StringImpl::CreateUninitialized(3, data);
  data[0] = 'x';
  data[1] = 0x100;
  data[2] = 'z';
  EXPECT_EQ((*u)[1], 0x100);
}

TEST(StringImpl, EmptyStringsAreStaticSingletons) {
  EXPECT_EQ(Make8("").get(), StringImpl::Empty());
  EXPECT_EQ(StringImpl::Create(static_cast<const UChar*>(nullptr), 0).get(), StringImpl::Empty16Bit());
  EXPECT_TRUE(StringImpl::Empty()->Is8Bit());
  EXPECT_FALSE(StringImpl::Empty16Bit()->Is8Bit());
  EXPECT_TRUE(StringImpl::Empty()->IsStatic());
  EXPECT_FALSE(StringImpl::Empty()->HasOneRef());

  // 静态串的 AddRef/Release 是空操作：无论多少次都不会被销毁，也不改变计数。
  unsigned count = StringImpl::Empty()->RefCountForTesting();
  for (int i = 0; i < 100; ++i) {
    scoped_refptr<StringImpl> a = StringImpl::Empty();
    scoped_refptr<StringImpl> b = a;
  }
  EXPECT_EQ(StringImpl::Empty()->RefCountForTesting(), count);
}

TEST(StringImpl, RefCountingSharesStorage) {
  size_t before = LiveBufferAllocations();
  scoped_refptr<StringImpl> a = Make8("shared");
  {
    scoped_refptr<StringImpl> b = a;  // "拷贝字符串" 只是 +1
    EXPECT_EQ(a->RefCountForTesting(), 2u);
    EXPECT_EQ(LiveBufferAllocations(), before + 1);
  }
  EXPECT_TRUE(a->HasOneRef());
  a = nullptr;
  EXPECT_EQ(LiveBufferAllocations(), before);
}

TEST(StringImpl, HashIsLazyCachedAndBitnessIndependent) {
  auto s8 = Make8("hash me");
  auto s16 = Make16(u"hash me");
  EXPECT_FALSE(s8->HasHash());
  unsigned h = s8->GetHash();
  EXPECT_TRUE(s8->HasHash());
  EXPECT_EQ(s8->ExistingHash(), h);
  EXPECT_EQ(h, WTF::StringHasher::ComputeHashAndMaskTop8Bits(
                   reinterpret_cast<const LChar*>("hash me"), 7u));
  EXPECT_EQ(s16->GetHash(), h);  // 8 位与 16 位相同内容哈希相同
  EXPECT_EQ(h >> 24, 0u);        // 只占低 24 位

  // 标志位与哈希互不干扰
  s8->SetIsAtomic();
  EXPECT_TRUE(s8->IsAtomic());
  EXPECT_EQ(s8->GetHash(), h);
  EXPECT_TRUE(s8->Is8Bit());
  s8->UnsetIsAtomic();
  EXPECT_FALSE(s8->IsAtomic());
  EXPECT_EQ(s8->GetHash(), h);
}

TEST(StringImpl, ConcurrentLazyHashOnSharedStaticString) {
  // 静态空串可被所有线程使用；多个线程同时惰性计算哈希，结果一致且标志不受损。
  std::atomic<unsigned> hashes[4];
  std::vector<std::thread> threads;
  for (int t = 0; t < 4; ++t)
    threads.emplace_back([&, t] { hashes[t] = StringImpl::Empty16Bit()->GetHash(); });
  for (auto& th : threads)
    th.join();
  for (auto& h : hashes)
    EXPECT_EQ(h.load(), hashes[0].load());
  EXPECT_FALSE(StringImpl::Empty16Bit()->Is8Bit());
  EXPECT_TRUE(StringImpl::Empty16Bit()->IsStatic());
}

TEST(StringImpl, Create8BitIfPossible) {
  const UChar latin1[] = {'c', 'a', 'f', 0xE9};
  auto a = StringImpl::Create8BitIfPossible(latin1, 4);
  EXPECT_TRUE(a->Is8Bit());
  EXPECT_EQ((*a)[3], 0xE9);
  const UChar wide[] = {'x', 0x100};
  EXPECT_FALSE(StringImpl::Create8BitIfPossible(wide, 2)->Is8Bit());
}

TEST(StringImpl, CachedAsciiProperties) {
  EXPECT_TRUE(Make8("abc def")->ContainsOnlyASCIIOrEmpty());
  EXPECT_TRUE(Make8("abc def")->IsLowerASCII());
  EXPECT_FALSE(Make8("abC")->IsLowerASCII());
  EXPECT_FALSE(Make8("caf\xE9")->ContainsOnlyASCIIOrEmpty());
  EXPECT_TRUE(Make8("caf\xE9")->IsLowerASCII());
  EXPECT_FALSE(Make16(u"\u4F60")->ContainsOnlyASCIIOrEmpty());
  EXPECT_TRUE(Make16(u"plain")->ContainsOnlyASCIIOrEmpty());
  EXPECT_TRUE(StringImpl::Empty()->ContainsOnlyASCIIOrEmpty());

  auto s = Make8("Mixed");
  unsigned h = s->GetHash();
  EXPECT_FALSE(s->IsLowerASCII());  // 计算 ASCII 标志不会破坏已缓存的哈希
  EXPECT_EQ(s->ExistingHash(), h);
}

TEST(StringImpl, EqualityAcrossBitness) {
  auto a8 = Make8("same");
  auto a16 = Make16(u"same");
  auto b8 = Make8("diff");
  EXPECT_TRUE(WTF::Equal(a8.get(), a16.get()));
  EXPECT_TRUE(WTF::Equal(a16.get(), a8.get()));
  EXPECT_FALSE(WTF::Equal(a8.get(), b8.get()));
  EXPECT_FALSE(WTF::Equal(a8.get(), nullptr));
  EXPECT_TRUE(WTF::Equal(static_cast<StringImpl*>(nullptr), static_cast<StringImpl*>(nullptr)));
  EXPECT_TRUE(WTF::Equal(a8.get(), reinterpret_cast<const LChar*>("same"), 4));
  EXPECT_TRUE(WTF::Equal(a8.get(), u"same", 4));
  EXPECT_TRUE(WTF::EqualIgnoringASCIICase(Make8("HeLLo").get(), Make16(u"hello").get()));
  EXPECT_FALSE(WTF::EqualIgnoringASCIICase(Make8("hello").get(), Make8("hellp").get()));

  // 哈希快速排除：两者都已缓存哈希且不同则直接返回 false
  a8->GetHash();
  b8->GetHash();
  EXPECT_FALSE(WTF::Equal(a8.get(), b8.get()));
}

TEST(StringImpl, Substring) {
  auto s = Make8("hello world");
  EXPECT_EQ(s->Substring(0, 100).get(), s.get());  // 覆盖整串：共享自身
  auto sub = s->Substring(6, 5);
  EXPECT_TRUE(WTF::Equal(sub.get(), reinterpret_cast<const LChar*>("world"), 5));
  EXPECT_EQ(s->Substring(6, 100)->length(), 5u);
  EXPECT_EQ(s->Substring(20, 1).get(), StringImpl::Empty());
  EXPECT_EQ(Make16(u"abc")->Substring(3, 1).get(), StringImpl::Empty16Bit());
}

TEST(StringView, NullEmptyAndSources) {
  StringView null_view;
  EXPECT_TRUE(null_view.IsNull());
  EXPECT_TRUE(null_view.empty());
  EXPECT_TRUE(StringView(static_cast<const StringImpl*>(nullptr)).IsNull());

  StringView empty_literal("");
  EXPECT_FALSE(empty_literal.IsNull());
  EXPECT_TRUE(empty_literal.empty());
  EXPECT_FALSE(null_view == empty_literal);  // null 与 empty 不同
  EXPECT_TRUE(null_view == StringView());

  StringView from_char("abc");
  EXPECT_TRUE(from_char.Is8Bit());  // 位宽借助静态空串记录
  EXPECT_EQ(from_char.length(), 3u);
  StringView from_uchar(u"abc", 3);
  EXPECT_FALSE(from_uchar.Is8Bit());
  EXPECT_TRUE(from_char == from_uchar);
  EXPECT_TRUE(from_char != StringView("abd"));
}

TEST(StringView, SharedImplAndToImpl) {
  auto s = Make8("hello world");
  StringView whole(s.get());
  EXPECT_EQ(whole.SharedImpl(), s.get());
  size_t before = LiveBufferAllocations();
  EXPECT_EQ(whole.ToImpl().get(), s.get());  // 零拷贝
  EXPECT_EQ(LiveBufferAllocations(), before);

  StringView part(s.get(), 6);
  EXPECT_EQ(part.SharedImpl(), nullptr);
  EXPECT_TRUE(part == StringView("world"));
  auto copied = part.ToImpl();
  EXPECT_NE(copied.get(), s.get());
  EXPECT_TRUE(WTF::Equal(copied.get(), reinterpret_cast<const LChar*>("world"), 5));

  StringView sub(part, 1, 3);
  EXPECT_TRUE(sub == StringView("orl"));
  EXPECT_EQ(StringView().ToImpl(), nullptr);
}

TEST(StringView, HashAsciiAndCaseInsensitiveCompare) {
  auto s = Make16(u"Key");
  EXPECT_EQ(StringView("Key").GetHash(), s->GetHash());
  EXPECT_EQ(StringView(s.get()).GetHash(), s->GetHash());
  EXPECT_TRUE(StringView("abc").ContainsOnlyASCIIOrEmpty());
  EXPECT_FALSE(StringView(u"\u00E9", 1).ContainsOnlyASCIIOrEmpty());
  EXPECT_TRUE(WTF::EqualIgnoringASCIICase(StringView("CONTENT-type"), StringView(u"content-TYPE", 12)));
  EXPECT_FALSE(WTF::EqualIgnoringASCIICase(StringView("a"), StringView("ab")));

  wtf_size_t visited = StringView(u"xyz", 3).VisitCharacters([](const auto* chars, wtf_size_t n) {
    return static_cast<wtf_size_t>(sizeof(*chars) * n);
  });
  EXPECT_EQ(visited, 6u);
}

#if WTF_DCHECK_IS_ON
TEST(StringImpl, DchecksWrongBitnessAccess) {
  auto s = Make8("abc");
  EXPECT_CHECK_DEATH(s->Characters16());
  EXPECT_CHECK_DEATH((*s)[3]);
}
#endif
