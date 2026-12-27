// BloomFilter / CountingBloomFilter：用极小的内存回答"某元素是否**可能**在集合中"
// （对应 Blink wtf/bloom_filter.h；WebKit wtf/BloomFilter.h）。
//
// Blink 最典型的用途是 CSS 选择器匹配的"祖先过滤器"（SelectorFilter）：
//   匹配 `.a .b .c span` 时，需要判断当前元素的祖先中是否有 class=a/b/c 的元素。
//   遍历 DOM 时把每个祖先的 tag/id/class 哈希 Add 进过滤器，离开子树时再 Remove；
//   对每条规则先问 MayContain(...)，只要有一个"肯定没有"，就能跳过昂贵的逐级祖先匹配。
//
// 特性：
//   - 只有假阳性（说"可能有"但其实没有），**绝无假阴性**（说"没有"就一定没有）。
//   - 每个元素只用 k = 2 个位置，且两个位置取自**同一个哈希值**的两段，不需要再算第二个哈希。
//     字符串哈希已缓存在 StringImpl 中（AtomicString 的哈希必然已计算），因此 Add/MayContain 几乎是零成本。
//
// 理论假阳性率（m 个槽位、插入 n 个元素、k = 2）：p ≈ (1 - e^(-2n/m))²。
//   m = 4096、n = 256 时 p ≈ 1.4%。
#ifndef WTF_BLOOM_FILTER_H_
#define WTF_BLOOM_FILTER_H_

#include <cstdint>
#include <cstring>

#include "wtf/allocator/allocator.h"
#include "wtf/assertions.h"
#include "wtf/text/atomic_string.h"
#include "wtf/text/wtf_string.h"

namespace WTF {

namespace internal {

// 两个槽位索引分别取哈希的 [0, keyBits) 位与 [keyBits, 2*keyBits) 位。
// StringImpl 的哈希只有 24 位（高 8 位是标志），因此 keyBits 最大为 12，两段才互不重叠。
// （Blink 的 32 位哈希使用 hash 与 hash >> 16。）
template <unsigned keyBits>
struct BloomFilterKeys {
  static_assert(keyBits >= 1 && keyBits <= 12, "keyBits 必须在 [1, 12]：两个索引要从 24 位哈希中取互不重叠的两段");
  static constexpr unsigned kTableSize = 1u << keyBits;
  static constexpr unsigned kKeyMask = kTableSize - 1;
  static unsigned First(unsigned hash) { return hash & kKeyMask; }
  static unsigned Second(unsigned hash) { return (hash >> keyBits) & kKeyMask; }
};

inline unsigned StringHashForBloom(const String& string) {
  DCHECK(!string.IsNull());
  return string.Impl()->GetHash();
}
inline unsigned StringHashForBloom(const AtomicString& string) {
  DCHECK(!string.IsNull());
  return string.Impl()->ExistingHash();  // 原子串入表时哈希必然已算好
}

}  // namespace internal

// ---------------------------------------------------------------------------
// BloomFilter：每个槽位 1 bit，只能添加不能删除。2^keyBits 位，keyBits = 12 时仅 512 字节。
// ---------------------------------------------------------------------------
template <unsigned keyBits>
class BloomFilter {
  USING_FAST_MALLOC(BloomFilter);
  using Keys = internal::BloomFilterKeys<keyBits>;

 public:
  static constexpr unsigned kTableSize = Keys::kTableSize;

  BloomFilter() { Clear(); }

  void Add(unsigned hash) {
    SetBit(Keys::First(hash));
    SetBit(Keys::Second(hash));
  }
  bool MayContain(unsigned hash) const {
    return GetBit(Keys::First(hash)) && GetBit(Keys::Second(hash));
  }
  void Add(const String& s) { Add(internal::StringHashForBloom(s)); }
  void Add(const AtomicString& s) { Add(internal::StringHashForBloom(s)); }
  bool MayContain(const String& s) const { return MayContain(internal::StringHashForBloom(s)); }
  bool MayContain(const AtomicString& s) const {
    return MayContain(internal::StringHashForBloom(s));
  }

  // 并集：两个过滤器合并后，对两者的成员都不会给出假阴性。
  void Merge(const BloomFilter& other) {
    for (unsigned i = 0; i < kWords; ++i)
      words_[i] |= other.words_[i];
  }
  void Clear() { std::memset(words_, 0, sizeof(words_)); }
  bool IsClear() const {
    for (uint64_t word : words_) {
      if (word)
        return false;
    }
    return true;
  }

 private:
  static constexpr unsigned kWords = (kTableSize + 63) / 64;
  void SetBit(unsigned i) { words_[i / 64] |= uint64_t{1} << (i % 64); }
  bool GetBit(unsigned i) const { return (words_[i / 64] >> (i % 64)) & 1; }

  uint64_t words_[kWords];
};

// ---------------------------------------------------------------------------
// CountingBloomFilter：每个槽位是 8 位计数器，因此支持 Remove。
// 祖先过滤器需要"进入子树时 Add、离开时 Remove"，所以 Blink 用的是计数版本。
// ---------------------------------------------------------------------------
template <unsigned keyBits>
class CountingBloomFilter {
  USING_FAST_MALLOC(CountingBloomFilter);
  using Keys = internal::BloomFilterKeys<keyBits>;

 public:
  static constexpr unsigned kTableSize = Keys::kTableSize;
  static constexpr uint8_t kMaximumCount = 0xFF;

  CountingBloomFilter() { Clear(); }

  void Add(unsigned hash) {
    Increment(table_[Keys::First(hash)]);
    Increment(table_[Keys::Second(hash)]);
  }
  // 只能移除确实添加过的元素，否则会破坏其他元素（产生假阴性）。
  void Remove(unsigned hash) {
    Decrement(table_[Keys::First(hash)]);
    Decrement(table_[Keys::Second(hash)]);
  }
  bool MayContain(unsigned hash) const {
    return table_[Keys::First(hash)] && table_[Keys::Second(hash)];
  }

  void Add(const String& s) { Add(internal::StringHashForBloom(s)); }
  void Add(const AtomicString& s) { Add(internal::StringHashForBloom(s)); }
  void Remove(const String& s) { Remove(internal::StringHashForBloom(s)); }
  void Remove(const AtomicString& s) { Remove(internal::StringHashForBloom(s)); }
  bool MayContain(const String& s) const { return MayContain(internal::StringHashForBloom(s)); }
  bool MayContain(const AtomicString& s) const {
    return MayContain(internal::StringHashForBloom(s));
  }

  void Clear() { std::memset(table_, 0, sizeof(table_)); }
  // 所有计数器为 0。注意：已饱和的计数器永不归零，因此 Add/Remove 配对后也可能不为空。
  bool LikelyEmpty() const {
    for (uint8_t count : table_) {
      if (count)
        return false;
    }
    return true;
  }
  // 是否有计数器已饱和（此后它对应的位置永远"可能存在"，假阳性率上升，但仍无假阴性）。
  bool IsSaturated() const {
    for (uint8_t count : table_) {
      if (count == kMaximumCount)
        return true;
    }
    return false;
  }

 private:
  // 饱和计数：计数器到达上限后不再增减。若饱和后还允许减，
  // 实际个数 > 255 时就会被减到 0，造成假阴性——这正是过滤器绝对不能出现的错误。
  static void Increment(uint8_t& count) {
    if (count < kMaximumCount)
      ++count;
  }
  static void Decrement(uint8_t& count) {
    DCHECK(count);  // Remove 了一个从未 Add 的元素
    if (count < kMaximumCount)
      --count;
  }

  uint8_t table_[kTableSize];
};

}  // namespace WTF

using WTF::BloomFilter;
using WTF::CountingBloomFilter;

#endif  // WTF_BLOOM_FILTER_H_
