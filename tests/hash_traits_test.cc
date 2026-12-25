#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "mini_test.h"
#include "wtf/hash_functions.h"
#include "wtf/hash_traits.h"
#include "wtf/text/string_hasher.h"

namespace {

// 统计 hash & mask 在各桶上的分布：返回最满的桶里的元素个数。
template <typename F>
unsigned MaxBucketLoad(unsigned count, unsigned buckets, F hash_of) {
  std::vector<unsigned> load(buckets);
  unsigned max = 0;
  for (unsigned i = 0; i < count; ++i) {
    unsigned b = hash_of(i) & (buckets - 1);
    max = std::max(max, ++load[b]);
  }
  return max;
}

struct Node : RefCounted<Node> {};

enum class Color : uint8_t { kRed, kGreen, kBlue };

}  // namespace

TEST(HashFunctions, HashIntIsBijectiveOnSample) {
  std::set<uint32_t> seen;
  for (uint32_t i = 0; i < 100000; ++i)
    seen.insert(WTF::HashInt(i));
  EXPECT_EQ(seen.size(), 100000u);
}

TEST(HashFunctions, StridedKeysSpreadAcrossLowBits) {
  // 步长 16 的整数直接取低 10 位会全部落进 64 个桶；混合后应接近均匀。
  // 1024 个桶放 16384 个键，平均 16 个。
  unsigned identity = MaxBucketLoad(16384, 1024, [](unsigned i) { return i * 16; });
  unsigned mixed =
      MaxBucketLoad(16384, 1024, [](unsigned i) { return WTF::HashInt(uint32_t(i * 16)); });
  EXPECT_EQ(identity, 256u);
  EXPECT_LT(mixed, 48u);
}

TEST(HashFunctions, PointersSpreadAcrossLowBits) {
  // 模拟 16 字节对齐的连续对象地址。
  uintptr_t base = 0x7f0012340000;
  unsigned mixed = MaxBucketLoad(16384, 1024, [base](unsigned i) {
    return WTF::HashPointer(reinterpret_cast<const void*>(base + i * 16));
  });
  EXPECT_LT(mixed, 48u);
}

TEST(HashFunctions, HashIntegralWidths) {
  EXPECT_EQ(WTF::HashIntegral<int8_t>(-1), WTF::HashInt(uint32_t(0xff)));
  EXPECT_EQ(WTF::HashIntegral<int32_t>(-1), WTF::HashInt(uint32_t(0xffffffff)));
  EXPECT_EQ(WTF::HashIntegral<uint64_t>(1ull << 40), WTF::HashInt(uint64_t(1ull << 40)));
  // 64 位哈希必须用到高 32 位。
  EXPECT_NE(WTF::HashInt(uint64_t(1)), WTF::HashInt(uint64_t(1) | (1ull << 32)));
}

TEST(HashFunctions, HashIntsOrderMatters) {
  EXPECT_NE(WTF::HashInts(1, 2), WTF::HashInts(2, 1));
  std::set<uint32_t> seen;
  for (uint32_t a = 0; a < 100; ++a)
    for (uint32_t b = 0; b < 100; ++b)
      seen.insert(WTF::HashInts(WTF::HashInt(a), WTF::HashInt(b)));
  EXPECT_GT(seen.size(), 9990u);
}

TEST(HashFunctions, DoubleHashProbeVisitsWholeTable) {
  // 奇数步长 + 2 的幂容量：探测序列不重复地遍历所有桶。
  const unsigned size = 64;
  for (uint32_t key = 1; key < 50; ++key) {
    uint32_t h = WTF::HashInt(key);
    uint32_t step = WTF::DoubleHash(h) | 1;
    std::set<unsigned> visited;
    unsigned i = h & (size - 1);
    for (unsigned n = 0; n < size; ++n) {
      visited.insert(i);
      i = (i + step) & (size - 1);
    }
    ASSERT_EQ(visited.size(), size);
  }
}

TEST(StringHasher, SameHashFor8And16Bit) {
  const LChar latin1[] = {'h', 'e', 'l', 'l', 'o', 0xE9};
  const UChar utf16[] = {u'h', u'e', u'l', u'l', u'o', 0xE9};
  EXPECT_EQ(StringHasher::ComputeHashAndMaskTop8Bits(latin1, 6),
            StringHasher::ComputeHashAndMaskTop8Bits(utf16, 6));
}

TEST(StringHasher, IncrementalEqualsBulk) {
  const char* text = "incremental hashing!";  // 奇数长度覆盖悬挂字符路径
  unsigned length = static_cast<unsigned>(std::strlen(text));
  const LChar* chars = reinterpret_cast<const LChar*>(text);
  StringHasher one_by_one;
  for (unsigned i = 0; i < length; ++i)
    one_by_one.AddCharacter(chars[i]);
  StringHasher mixed;
  mixed.AddCharacter(chars[0]);
  mixed.AddCharacters(chars + 1, 6);
  mixed.AddCharacters(chars[7], chars[8]);
  mixed.AddCharacters(chars + 9, length - 9);
  unsigned bulk = StringHasher::ComputeHashAndMaskTop8Bits(chars, length);
  EXPECT_EQ(one_by_one.HashWithTop8BitsMasked(), bulk);
  EXPECT_EQ(mixed.HashWithTop8BitsMasked(), bulk);
}

TEST(StringHasher, Top8BitsMaskedAndNonZero) {
  std::set<unsigned> seen;
  for (int i = 0; i < 10000; ++i) {
    std::string s = "key" + std::to_string(i);
    unsigned h = StringHasher::ComputeHashAndMaskTop8Bits(
        reinterpret_cast<const LChar*>(s.data()), static_cast<unsigned>(s.size()));
    ASSERT_EQ(h >> 24, 0u);
    ASSERT_NE(h, 0u);
    seen.insert(h);
  }
  EXPECT_GT(seen.size(), 9990u);  // 24 位空间里 1 万个键，碰撞应极少
  EXPECT_NE(StringHasher::ComputeHashAndMaskTop8Bits(static_cast<const LChar*>(nullptr), 0), 0u);
}

TEST(StringHasher, CaseFoldingConverter) {
  struct ToLower {
    UChar operator()(LChar c) const {
      return static_cast<UChar>((c >= 'A' && c <= 'Z') ? c + 32 : c);
    }
  };
  const LChar upper[] = {'D', 'I', 'V'};
  const LChar lower[] = {'d', 'i', 'v'};
  EXPECT_EQ(StringHasher::ComputeHash(upper, 3, ToLower()), StringHasher::ComputeHash(lower, 3));
  EXPECT_NE(StringHasher::ComputeHash(upper, 3), StringHasher::ComputeHash(lower, 3));
}

TEST(HashTraits, IntegerSpecialValues) {
  using T = HashTraits<int>;
  static_assert(T::kEmptyValueIsZero, "");
  EXPECT_TRUE(T::IsEmptyValue(0));
  int slot = 5;
  T::ConstructDeletedValue(slot);
  EXPECT_EQ(slot, -1);
  EXPECT_TRUE(T::IsDeletedValue(slot));

  using Z = WTF::IntWithZeroKeyHashTraits<unsigned>;
  static_assert(!Z::kEmptyValueIsZero, "");
  EXPECT_FALSE(Z::IsEmptyValue(0));
  EXPECT_FALSE(Z::IsDeletedValue(0));
  EXPECT_TRUE(Z::IsEmptyValue(UINT32_MAX));
  EXPECT_TRUE(Z::IsDeletedValue(UINT32_MAX - 1));
}

TEST(HashTraits, EnumAllowsZero) {
  using T = HashTraits<Color>;
  EXPECT_FALSE(T::IsEmptyValue(Color::kRed));
  EXPECT_FALSE(T::IsDeletedValue(Color::kRed));
  Color slot = Color::kBlue;
  T::ConstructDeletedValue(slot);
  EXPECT_TRUE(T::IsDeletedValue(slot));
  EXPECT_NE(T::GetHash(Color::kRed), T::GetHash(Color::kGreen));
}

TEST(HashTraits, FloatBitwiseEquality) {
  using T = HashTraits<double>;
  double nan = std::numeric_limits<double>::quiet_NaN();
  EXPECT_TRUE(T::Equal(nan, nan));      // 按位相等：NaN 可作为键
  EXPECT_FALSE(T::Equal(0.0, -0.0));    // +0 与 -0 是不同键
  EXPECT_EQ(T::GetHash(nan), T::GetHash(nan));
  EXPECT_TRUE(T::IsEmptyValue(INFINITY));
  double slot = 1;
  T::ConstructDeletedValue(slot);
  EXPECT_TRUE(T::IsDeletedValue(slot));
  EXPECT_FALSE(T::IsEmptyValue(slot));
}

TEST(HashTraits, RawPointer) {
  using T = HashTraits<int*>;
  static_assert(T::kEmptyValueIsZero, "");
  int x = 0;
  EXPECT_TRUE(T::IsEmptyValue(nullptr));
  EXPECT_FALSE(T::IsDeletedValue(&x));
  int* slot = &x;
  T::ConstructDeletedValue(slot);
  EXPECT_TRUE(T::IsDeletedValue(slot));
  EXPECT_EQ(T::GetHash(&x), WTF::HashPointer(&x));
}

TEST(HashTraits, ScopedRefptrDeletedValueKeepsRefCount) {
  using T = HashTraits<scoped_refptr<Node>>;
  static_assert(T::kEmptyValueIsZero && T::kNeedsDestruction, "");
  static_assert(std::is_same_v<T::PeekInType, const Node*>, "");
  scoped_refptr<Node> node = WTF::MakeRefCounted<Node>();
  // 用裸指针查找与用 scoped_refptr 查找结果一致，且不改变引用计数。
  EXPECT_EQ(T::GetHash(node.get()), T::GetHash(node));
  EXPECT_TRUE(T::Equal(node, node.get()));
  EXPECT_TRUE(node->HasOneRef());

  alignas(scoped_refptr<Node>) unsigned char storage[sizeof(scoped_refptr<Node>)];
  auto& slot = *reinterpret_cast<scoped_refptr<Node>*>(storage);
  T::ConstructDeletedValue(slot);
  EXPECT_TRUE(T::IsDeletedValue(slot));
  EXPECT_FALSE(T::IsEmptyValue(slot));
  EXPECT_FALSE(T::IsDeletedValue(T::EmptyValue()));
  // 墓碑永不析构：这里也不调用 slot.~scoped_refptr()。
}

TEST(HashTraits, UniquePtr) {
  using T = HashTraits<std::unique_ptr<int>>;
  auto p = std::make_unique<int>(3);
  EXPECT_TRUE(T::Equal(p, p.get()));
  EXPECT_TRUE(T::IsEmptyValue(T::EmptyValue()));
  alignas(std::unique_ptr<int>) unsigned char storage[sizeof(std::unique_ptr<int>)];
  auto& slot = *reinterpret_cast<std::unique_ptr<int>*>(storage);
  T::ConstructDeletedValue(slot);
  EXPECT_TRUE(T::IsDeletedValue(slot));
  EXPECT_FALSE(T::IsEmptyValue(slot));
}

TEST(HashTraits, PairCombinesMembers) {
  using T = HashTraits<std::pair<int, Node*>>;
  static_assert(T::kEmptyValueIsZero, "");
  Node* n = reinterpret_cast<Node*>(0x1000);
  EXPECT_TRUE(T::IsEmptyValue(T::EmptyValue()));
  EXPECT_FALSE(T::IsEmptyValue({0, n}));  // 只有两个成员都为空才算空
  EXPECT_NE(T::GetHash({1, n}), T::GetHash({2, n}));
  EXPECT_TRUE(T::Equal({1, n}, {1, n}));
  std::pair<int, Node*> slot{7, n};
  T::ConstructDeletedValue(slot);
  EXPECT_TRUE(T::IsDeletedValue(slot));
  EXPECT_EQ(slot.second, nullptr);

  using P = HashTraits<std::pair<int, double>>;
  static_assert(!P::kEmptyValueIsZero, "double 的空值是 +inf，不是全 0");
  using U = HashTraits<std::pair<int, std::unique_ptr<int>>>;
  static_assert(U::kNeedsDestruction, "");
}
