// StringHasher：字符串哈希。
//
// 基于 Paul Hsieh 的 SuperFastHash（WebKit/Blink 使用多年，后来才换成 rapidhash）。
// 设计要点：
//  1. 以 UChar 为单位计算：同样内容的 8 位（Latin-1）与 16 位字符串必须得到相同哈希，
//     否则 AtomicString 表里会出现"内容相同但哈希不同"的两份字符串。
//  2. 一次处理两个字符，结尾若剩奇数个字符单独处理。
//  3. 结果的高 8 位被清掉：StringImpl 把哈希缓存在 32 位字段里，高 8 位留给标志位
//     （是否 8 位、是否 atomic、是否静态……）。
//  4. 结果永不为 0：StringImpl 用 0 表示"尚未计算"，从而实现惰性缓存。
//  5. 可增量计算（AddCharacter），StringBuilder 等可以边追加边哈希。
#ifndef WTF_TEXT_STRING_HASHER_H_
#define WTF_TEXT_STRING_HASHER_H_

#include <cstdint>

#include "wtf/text/wtf_uchar.h"

namespace WTF {

class StringHasher {
 public:
  static constexpr unsigned kFlagCount = 8;  // 高 8 位留给 StringImpl 的标志位

  // 默认"转换器"：原样返回；传入大小写折叠转换器即可得到大小写不敏感的哈希。
  struct IdentityConverter {
    template <typename T>
    UChar operator()(T c) const { return static_cast<UChar>(c); }
  };

  StringHasher() = default;

  void AddCharacter(UChar c) {
    if (has_pending_character_) {
      has_pending_character_ = false;
      AddCharactersAssumingAligned(pending_character_, c);
      return;
    }
    pending_character_ = c;
    has_pending_character_ = true;
  }

  void AddCharacters(UChar a, UChar b) {
    if (has_pending_character_) {
      // 已有一个悬挂字符：与 a 配对，b 成为新的悬挂字符。
      has_pending_character_ = false;
      AddCharactersAssumingAligned(pending_character_, a);
      pending_character_ = b;
      has_pending_character_ = true;
      return;
    }
    AddCharactersAssumingAligned(a, b);
  }

  template <typename T, typename Converter = IdentityConverter>
  void AddCharacters(const T* data, unsigned length, Converter convert = Converter()) {
    if (length && has_pending_character_) {
      has_pending_character_ = false;
      AddCharactersAssumingAligned(pending_character_, convert(*data++));
      --length;
    }
    for (unsigned i = length / 2; i; --i, data += 2)
      AddCharactersAssumingAligned(convert(data[0]), convert(data[1]));
    if (length & 1)
      AddCharacter(convert(*data));
  }

  // 清掉高 8 位后的哈希（StringImpl 存储用）。
  unsigned HashWithTop8BitsMasked() const {
    unsigned result = AvalancheBits() & ((1u << (32 - kFlagCount)) - 1);
    // 0 保留为"未计算"，换成一个非零值。
    return result ? result : (0x80000000u >> kFlagCount);
  }

  // 完整 32 位哈希（同样避开 0）。
  unsigned GetHash() const {
    unsigned result = AvalancheBits();
    return result ? result : 0x80000000u;
  }

  template <typename T, typename Converter = IdentityConverter>
  static unsigned ComputeHashAndMaskTop8Bits(const T* data, unsigned length,
                                             Converter convert = Converter()) {
    StringHasher hasher;
    hasher.AddCharacters(data, length, convert);
    return hasher.HashWithTop8BitsMasked();
  }

  template <typename T, typename Converter = IdentityConverter>
  static unsigned ComputeHash(const T* data, unsigned length, Converter convert = Converter()) {
    StringHasher hasher;
    hasher.AddCharacters(data, length, convert);
    return hasher.GetHash();
  }

  // 把任意内存当作 UChar 序列哈希（长度必须是 2 的倍数）。
  static unsigned HashMemory(const void* data, unsigned length) {
    // 用 memcpy 逐个取 UChar，避免未对齐访问。
    const unsigned char* bytes = static_cast<const unsigned char*>(data);
    StringHasher hasher;
    for (unsigned i = 0; i + 1 < length; i += 2)
      hasher.AddCharacter(static_cast<UChar>(bytes[i] | (bytes[i + 1] << 8)));
    return hasher.HashWithTop8BitsMasked();
  }

 private:
  // 黄金分割常数作为初始值。
  static constexpr unsigned kStringHashingStartValue = 0x9E3779B9u;

  void AddCharactersAssumingAligned(UChar a, UChar b) {
    hash_ += a;
    hash_ = (hash_ << 16) ^ ((static_cast<unsigned>(b) << 11) ^ hash_);
    hash_ += hash_ >> 11;
  }

  // 收尾"雪崩"：让最后几个字符的影响扩散到所有位。
  unsigned AvalancheBits() const {
    unsigned result = hash_;
    if (has_pending_character_) {
      result += pending_character_;
      result ^= result << 11;
      result += result >> 17;
    }
    result ^= result << 3;
    result += result >> 5;
    result ^= result << 2;
    result += result >> 15;
    result ^= result << 10;
    return result;
  }

  unsigned hash_ = kStringHashingStartValue;
  bool has_pending_character_ = false;
  UChar pending_character_ = 0;
};

}  // namespace WTF

using WTF::StringHasher;

#endif  // WTF_TEXT_STRING_HASHER_H_
