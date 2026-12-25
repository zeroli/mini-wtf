// "一次处理一个机器字"的 ASCII 快速路径（对应 Blink wtf/text/ascii_fast_path.h）。
//
// 判断一段文本是否全为 ASCII 是字符串系统里最热的操作之一：
//  - UTF-8 → 内部编码时，全 ASCII 可直接按字节拷贝成 8 位字符串；
//  - 16 位字符串能否"降级"为 8 位存储（省一半内存）；
//  - 大小写转换能否走纯 ASCII 快路径。
//
// 朴素做法每个字符一次比较+分支。这里的做法是：
//   把 8 字节（64 位机器）当成一个整数读出，把所有字 OR 到一起，最后与掩码做一次 AND。
//   LChar 掩码 0x8080808080808080：任一字节最高位为 1 即非 ASCII；
//   UChar 掩码 0xFF80FF80FF80FF80：任一 16 位单元 >= 0x80 即非 ASCII。
// 循环体内没有数据相关的分支，CPU 可以全速流水执行；编译器还常把它自动向量化。
#ifndef WTF_TEXT_ASCII_FAST_PATH_H_
#define WTF_TEXT_ASCII_FAST_PATH_H_

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "wtf/assertions.h"
#include "wtf/text/wtf_uchar.h"

namespace WTF {

using MachineWord = uintptr_t;
constexpr uintptr_t kMachineWordAlignmentMask = sizeof(MachineWord) - 1;

inline bool IsAlignedToMachineWord(const void* pointer) {
  return !(reinterpret_cast<uintptr_t>(pointer) & kMachineWordAlignmentMask);
}

template <typename T>
inline T* AlignToMachineWord(T* pointer) {
  return reinterpret_cast<T*>(reinterpret_cast<uintptr_t>(pointer) & ~kMachineWordAlignmentMask);
}

// 每种字符宽度对应的"非 ASCII 位"掩码，按机器字宽度展开。
template <size_t charSize>
struct NonASCIIMask;
template <>
struct NonASCIIMask<1> {
  static constexpr MachineWord Value() { return static_cast<MachineWord>(0x8080808080808080ULL); }
};
template <>
struct NonASCIIMask<2> {
  static constexpr MachineWord Value() { return static_cast<MachineWord>(0xFF80FF80FF80FF80ULL); }
};

template <typename CharType>
inline bool IsAllASCII(MachineWord word) {
  return !(word & NonASCIIMask<sizeof(CharType)>::Value());
}

// 返回 [characters, characters + length) 是否全为 ASCII。
// 步骤：①逐字符处理到机器字对齐；②按字 OR 累积；③处理尾部剩余字符。
// 对齐读取避免了跨 cache line / 跨页的非对齐访问。
template <typename CharType>
inline bool CharactersAreAllASCII(const CharType* characters, size_t length) {
  DCHECK(length == 0 || characters);
  MachineWord all_char_bits = 0;
  const CharType* end = characters + length;

  // ① 前导部分：逐字符直到对齐。
  while (!IsAlignedToMachineWord(characters) && characters != end) {
    all_char_bits |= *characters;
    ++characters;
  }

  // ② 主体：一次一个机器字。用 memcpy 读取以符合严格别名规则（编译器会生成单条 load）。
  constexpr size_t kCharsPerWord = sizeof(MachineWord) / sizeof(CharType);
  const CharType* word_end = AlignToMachineWord(end);
  while (characters < word_end) {
    MachineWord word;
    std::memcpy(&word, characters, sizeof(word));
    all_char_bits |= word;
    characters += kCharsPerWord;
  }

  // ③ 尾部。
  while (characters != end) {
    all_char_bits |= *characters;
    ++characters;
  }

  return IsAllASCII<CharType>(all_char_bits);
}

// 把已知全部 <= 0xFF 的 UChar 序列收窄为 LChar（16 位字符串降级为 8 位时使用）。
// 写成简单循环：GCC/Clang -O2 会把它向量化为 pack 指令（Blink 另有手写 SSE2 版本）。
inline void CopyLCharsFromUCharSource(LChar* destination, const UChar* source, size_t length) {
  for (size_t i = 0; i < length; ++i) {
    DCHECK_LE(source[i], 0xFF);
    destination[i] = static_cast<LChar>(source[i]);
  }
}

}  // namespace WTF

using WTF::CharactersAreAllASCII;

#endif  // WTF_TEXT_ASCII_FAST_PATH_H_
