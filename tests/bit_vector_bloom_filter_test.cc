// BitVector / BloomFilter / CountingBloomFilter 单元测试。
#include "wtf/bit_vector.h"

#include <memory>

#include "check_helper.h"
#include "mini_test.h"
#include "wtf/allocator/partitions.h"
#include "wtf/bloom_filter.h"
#include "wtf/text/string_builder.h"

namespace WTF {
namespace {

size_t FastMallocCount() {
  return Partitions::FastMallocPartition()->GetStats().allocation_count;
}

AtomicString MakeKey(const char* prefix, int i) {
  StringBuilder sb;
  sb.Append(prefix);
  sb.AppendNumber(i);
  return sb.ToAtomicString();
}

// ---------------------------------------------------------------------------
// BitVector
// ---------------------------------------------------------------------------

TEST(BitVectorTest, InlineByDefault) {
  EXPECT_EQ(sizeof(BitVector), sizeof(void*));
  size_t before = FastMallocCount();
  BitVector bits;
  EXPECT_TRUE(bits.IsInline());
  EXPECT_EQ(bits.size(), BitVector::MaxInlineBits());
  bits.Set(0);
  bits.Set(62);
  bits.QuickSet(30, true);
  EXPECT_TRUE(bits.Get(0));
  EXPECT_TRUE(bits.Get(30));
  EXPECT_TRUE(bits.Get(62));
  EXPECT_FALSE(bits.Get(1));
  EXPECT_FALSE(bits.Get(1000));  // 越界读为 false
  EXPECT_EQ(bits.BitCount(), 3u);
  EXPECT_TRUE(bits.IsInline());
  EXPECT_EQ(FastMallocCount(), before);  // 63 位以内零分配
}

TEST(BitVectorTest, GrowsOutOfLinePreservingBits) {
  size_t before = FastMallocCount();
  {
    BitVector bits;
    bits.Set(5);
    bits.Set(62);
    bits.Set(63);  // 第 64 位：切换到外联模式
    EXPECT_FALSE(bits.IsInline());
    EXPECT_GE(bits.size(), 64u);
    EXPECT_EQ(FastMallocCount(), before + 1);
    EXPECT_TRUE(bits.Get(5));
    EXPECT_TRUE(bits.Get(62));
    EXPECT_TRUE(bits.Get(63));
    bits.Set(1000);
    EXPECT_TRUE(bits.Get(1000));
    EXPECT_FALSE(bits.Get(999));
    EXPECT_EQ(bits.BitCount(), 4u);
    EXPECT_EQ(FastMallocCount(), before + 1);  // 旧块已释放，只剩一个
  }
  EXPECT_EQ(FastMallocCount(), before);
}

TEST(BitVectorTest, SequentialSetGrowsGeometrically) {
  BitVector bits;
  size_t before = FastMallocCount();
  int reallocations = 0;
  wtf_size_t last_size = bits.size();
  for (wtf_size_t i = 0; i < 10000; ++i) {
    bits.Set(i);
    if (bits.size() != last_size) {
      ++reallocations;
      last_size = bits.size();
    }
  }
  EXPECT_LE(reallocations, 10);  // 倍增：约 log2(10000/63) ≈ 8 次
  EXPECT_EQ(bits.BitCount(), 10000u);
  EXPECT_EQ(FastMallocCount(), before + 1);
}

TEST(BitVectorTest, QuickOperationsCheckBounds) {
  BitVector bits(100);
  EXPECT_EQ(bits.size(), 100u);
  bits.QuickSet(99);
  EXPECT_TRUE(bits.QuickGet(99));
  bits.QuickClear(99);
  EXPECT_FALSE(bits.QuickGet(99));
  EXPECT_CHECK_DEATH(bits.QuickSet(100));
  EXPECT_CHECK_DEATH(bits.QuickGet(100));
  bits.Clear(5000);  // 越界 Clear 是 no-op
  EXPECT_EQ(bits.size(), 100u);
}

TEST(BitVectorTest, CopyAndMove) {
  BitVector inline_bits;
  inline_bits.Set(3);
  BitVector big;
  big.Set(200);
  big.Set(7);

  BitVector copy_inline(inline_bits);
  BitVector copy_big(big);
  EXPECT_TRUE(copy_inline == inline_bits);
  EXPECT_TRUE(copy_big == big);
  copy_big.Clear(200);
  EXPECT_TRUE(big.Get(200));  // 深拷贝

  copy_inline = big;  // 内联 ← 外联
  EXPECT_FALSE(copy_inline.IsInline());
  EXPECT_TRUE(copy_inline.Get(200));
  copy_inline = inline_bits;  // 外联 ← 内联：释放堆内存
  EXPECT_TRUE(copy_inline.IsInline());
  EXPECT_TRUE(copy_inline.Get(3));

  BitVector moved(std::move(big));
  EXPECT_TRUE(moved.Get(200));
  EXPECT_TRUE(big.IsInline());
  EXPECT_EQ(big.BitCount(), 0u);
}

TEST(BitVectorTest, ResizeTruncatesAndReturnsInline) {
  BitVector bits;
  bits.Set(10);
  bits.Set(50);
  bits.Set(130);
  bits.Resize(129);
  EXPECT_EQ(bits.size(), 129u);
  EXPECT_FALSE(bits.Get(130));
  EXPECT_EQ(bits.BitCount(), 2u);
  bits.Set(128);
  bits.Resize(40);  // 回到内联，40 位以上被清除
  EXPECT_TRUE(bits.IsInline());
  EXPECT_TRUE(bits.Get(10));
  EXPECT_FALSE(bits.Get(50));
  EXPECT_EQ(bits.BitCount(), 1u);

  BitVector shrink_inside_word(100);
  shrink_inside_word.Set(99);
  shrink_inside_word.Set(70);
  shrink_inside_word.Resize(80);  // 截断在同一个字内部：尾部位必须清零
  EXPECT_EQ(shrink_inside_word.BitCount(), 1u);
  shrink_inside_word.Resize(100);
  EXPECT_FALSE(shrink_inside_word.Get(99));
}

TEST(BitVectorTest, FindBit) {
  BitVector bits(300);
  bits.Set(0);
  bits.Set(64);
  bits.Set(65);
  bits.Set(299);
  EXPECT_EQ(bits.FindBit(0, true), 0u);
  EXPECT_EQ(bits.FindBit(1, true), 64u);
  EXPECT_EQ(bits.FindBit(66, true), 299u);
  EXPECT_EQ(bits.FindBit(300, true), kNotFound);
  EXPECT_EQ(bits.FindBit(0, false), 1u);
  EXPECT_EQ(bits.FindBit(64, false), 66u);

  BitVector full(130);
  for (wtf_size_t i = 0; i < 130; ++i)
    full.Set(i);
  EXPECT_EQ(full.FindBit(0, false), kNotFound);  // 尾部位（130..191）不能被当成 0
  BitVector inline_full;
  for (wtf_size_t i = 0; i < BitVector::MaxInlineBits(); ++i)
    inline_full.Set(i);
  EXPECT_TRUE(inline_full.IsInline());
  EXPECT_EQ(inline_full.FindBit(0, false), kNotFound);  // 标记位不算数据
  EXPECT_EQ(inline_full.BitCount(), 63u);
}

TEST(BitVectorTest, SetOperations) {
  BitVector a;
  a.Set(1);
  a.Set(2);
  BitVector b;
  b.Set(2);
  b.Set(100);

  BitVector merged = a;
  merged.Merge(b);
  EXPECT_EQ(merged.BitCount(), 3u);
  EXPECT_TRUE(merged.Get(100));

  BitVector filtered = merged;
  filtered.Filter(a);  // 外联 &= 内联：第二个字被清零
  EXPECT_TRUE(filtered == a);
  EXPECT_EQ(filtered.BitCount(), 2u);

  BitVector inline_filtered = a;
  inline_filtered.Filter(b);
  EXPECT_TRUE(inline_filtered.IsInline());
  EXPECT_EQ(inline_filtered.BitCount(), 1u);
  EXPECT_TRUE(inline_filtered.Get(2));

  BitVector excluded = merged;
  excluded.Exclude(a);
  EXPECT_EQ(excluded.BitCount(), 1u);
  EXPECT_TRUE(excluded.Get(100));
  BitVector inline_excluded = a;
  inline_excluded.Exclude(b);
  EXPECT_TRUE(inline_excluded.IsInline());
  EXPECT_EQ(inline_excluded.FindBit(0, true), 1u);
  EXPECT_EQ(inline_excluded.BitCount(), 1u);
}

TEST(BitVectorTest, EqualityIgnoresCapacity) {
  BitVector small;
  small.Set(5);
  BitVector large(500);
  large.Set(5);
  EXPECT_TRUE(small == large);
  EXPECT_TRUE(large == small);
  large.Set(400);
  EXPECT_TRUE(small != large);
  large.ClearAll();
  EXPECT_EQ(large.BitCount(), 0u);
  EXPECT_TRUE(large == BitVector());
}

// ---------------------------------------------------------------------------
// BloomFilter / CountingBloomFilter
// ---------------------------------------------------------------------------

TEST(BloomFilterTest, NoFalseNegatives) {
  auto filter = std::make_unique<BloomFilter<12>>();
  EXPECT_EQ(sizeof(BloomFilter<12>), 512u);
  EXPECT_TRUE(filter->IsClear());
  for (int i = 0; i < 500; ++i)
    filter->Add(MakeKey("item-", i));
  for (int i = 0; i < 500; ++i)
    EXPECT_TRUE(filter->MayContain(MakeKey("item-", i)));
  EXPECT_TRUE(filter->MayContain(String("item-7")));  // String 与 AtomicString 哈希一致
  filter->Clear();
  EXPECT_FALSE(filter->MayContain(MakeKey("item-", 1)));
}

TEST(BloomFilterTest, FalsePositiveRateNearTheory) {
  // m = 4096, n = 256, k = 2：理论 p ≈ 1.4%
  BloomFilter<12> filter;
  for (int i = 0; i < 256; ++i)
    filter.Add(MakeKey("member-", i));
  int false_positives = 0;
  const int kProbes = 10000;
  for (int i = 0; i < kProbes; ++i) {
    if (filter.MayContain(MakeKey("absent-", i)))
      ++false_positives;
  }
  EXPECT_LT(false_positives, kProbes * 3 / 100);  // < 3%
}

TEST(BloomFilterTest, Merge) {
  BloomFilter<10> a;
  BloomFilter<10> b;
  a.Add(MakeKey("a", 1));
  b.Add(MakeKey("b", 2));
  a.Merge(b);
  EXPECT_TRUE(a.MayContain(MakeKey("a", 1)));
  EXPECT_TRUE(a.MayContain(MakeKey("b", 2)));
}

TEST(CountingBloomFilterTest, AddRemoveLikeAncestorFilter) {
  // 模拟 DOM 遍历：进入元素时 Add，离开时 Remove
  auto filter = std::make_unique<CountingBloomFilter<12>>();
  AtomicString div("div"), section("section"), main_class("main");
  filter->Add(div);
  filter->Add(section);
  filter->Add(main_class);
  filter->Add(div);  // 嵌套的第二个 div
  EXPECT_TRUE(filter->MayContain(div));
  EXPECT_TRUE(filter->MayContain(main_class));

  filter->Remove(div);  // 离开内层 div：外层 div 仍在
  EXPECT_TRUE(filter->MayContain(div));
  filter->Remove(div);
  filter->Remove(main_class);
  filter->Remove(section);
  EXPECT_TRUE(filter->LikelyEmpty());
  EXPECT_FALSE(filter->MayContain(div));
}

TEST(CountingBloomFilterTest, SaturatedCountersNeverReturnToZero) {
  CountingBloomFilter<8> filter;
  const unsigned kHash = 0x1234;
  for (int i = 0; i < 300; ++i)  // 超过 255
    filter.Add(kHash);
  EXPECT_TRUE(filter.IsSaturated());
  for (int i = 0; i < 300; ++i)
    filter.Remove(kHash);
  // 饱和的计数器不再减少：宁可假阳性，也绝不产生假阴性
  EXPECT_TRUE(filter.MayContain(kHash));
  EXPECT_FALSE(filter.LikelyEmpty());
  filter.Clear();
  EXPECT_FALSE(filter.MayContain(kHash));
}

TEST(CountingBloomFilterTest, TwoSlotsComeFromDisjointHashBits) {
  CountingBloomFilter<12> filter;
  filter.Add(0x00ABC123u);  // 槽位 0x123 与 0xABC
  EXPECT_TRUE(filter.MayContain(0x00ABC123u));
  EXPECT_FALSE(filter.MayContain(0x00ABC124u));  // 第一个槽位不同
  EXPECT_FALSE(filter.MayContain(0x00ABD123u));  // 第二个槽位不同
  EXPECT_TRUE(filter.MayContain(0xFFABC123u));   // 高 8 位（标志位区域）不参与
}

}  // namespace
}  // namespace WTF
