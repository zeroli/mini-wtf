#include "wtf/bit_vector.h"

#include <algorithm>
#include <cstring>
#include <new>

#include "wtf/checked_numeric.h"
#include "wtf/math_extras.h"

namespace WTF {

BitVector::OutOfLineBits* BitVector::OutOfLineBits::Create(wtf_size_t num_bits) {
  CheckedNumeric<size_t> bytes = NumWordsFor(num_bits);
  bytes *= sizeof(uintptr_t);
  bytes += sizeof(OutOfLineBits);
  void* memory = Partitions::FastZeroedMalloc(bytes.ValueOrDie(), "BitVector::OutOfLineBits");
  return new (memory) OutOfLineBits(num_bits);
}

void BitVector::OutOfLineBits::Destroy(OutOfLineBits* bits) {
  bits->~OutOfLineBits();
  Partitions::FastFree(bits);
}

void BitVector::ResizeOutOfLine(wtf_size_t num_bits) {
  DCHECK_GT(num_bits, MaxInlineBits());
  OutOfLineBits* new_bits = OutOfLineBits::Create(num_bits);
  wtf_size_t new_words = new_bits->NumWords();
  if (IsInline()) {
    new_bits->Bits()[0] = bits_or_pointer_ & ~kInlineMarker;
  } else {
    OutOfLineBits* old_bits = GetOutOfLineBits();
    wtf_size_t copy_words = std::min(old_bits->NumWords(), new_words);
    std::memcpy(new_bits->Bits(), old_bits->Bits(), copy_words * sizeof(uintptr_t));
    OutOfLineBits::Destroy(old_bits);
  }
  // 不变式：num_bits 之外的"尾部位"恒为 0（BitCount / operator== / FindBit 依赖它）。
  if (wtf_size_t tail = num_bits % kBitsInPointer)
    new_bits->Bits()[new_words - 1] &= (uintptr_t{1} << tail) - 1;
  SetOutOfLineBits(new_bits);
}

void BitVector::Resize(wtf_size_t num_bits) {
  if (num_bits > MaxInlineBits()) {
    ResizeOutOfLine(num_bits);
    return;
  }
  // 回到内联：保留第一个字中前 num_bits 位。
  uintptr_t word = WordAt(0) & ((uintptr_t{1} << num_bits) - 1);
  if (!IsInline())
    OutOfLineBits::Destroy(GetOutOfLineBits());
  bits_or_pointer_ = MakeInlineBits(word);
}

void BitVector::ClearAll() {
  if (IsInline()) {
    bits_or_pointer_ = MakeInlineBits(0);
    return;
  }
  OutOfLineBits* bits = GetOutOfLineBits();
  std::memset(bits->Bits(), 0, bits->NumWords() * sizeof(uintptr_t));
}

void BitVector::Set(wtf_size_t bit) {
  if (bit >= size()) {
    // 按倍数增长：逐位 Set 递增的下标时不会每次都重新分配。
    CheckedNumeric<wtf_size_t> wanted = bit;
    wanted += 1;
    EnsureSize(std::max(wanted.ValueOrDie(), size() * 2));
  }
  QuickSet(bit);
}

void BitVector::AssignSlowCase(const BitVector& other) {
  if (other.IsInline()) {
    if (!IsInline())
      OutOfLineBits::Destroy(GetOutOfLineBits());
    bits_or_pointer_ = other.bits_or_pointer_;
    return;
  }
  const OutOfLineBits* source = other.GetOutOfLineBits();
  OutOfLineBits* copy = OutOfLineBits::Create(source->num_bits());
  std::memcpy(copy->Bits(), source->Bits(), source->NumWords() * sizeof(uintptr_t));
  if (!IsInline())
    OutOfLineBits::Destroy(GetOutOfLineBits());
  SetOutOfLineBits(copy);
}

wtf_size_t BitVector::BitCount() const {
  wtf_size_t count = 0;
  for (wtf_size_t i = 0; i < NumWords(); ++i)
    count += CountSetBits(WordAt(i));
  return count;
}

wtf_size_t BitVector::FindBit(wtf_size_t start, bool value) const {
  wtf_size_t limit = size();
  if (start >= limit)
    return kNotFound;
  // 查找 0 时把字取反，于是两种情况都变成"找下一个 1"。
  const uintptr_t flip = value ? 0 : ~uintptr_t{0};
  wtf_size_t word_index = start / kBitsInPointer;
  // 第一个字：屏蔽掉 start 之前的位。
  uintptr_t word = (WordAt(word_index) ^ flip) & (~uintptr_t{0} << (start % kBitsInPointer));
  for (;;) {
    if (word) {
      wtf_size_t index = word_index * kBitsInPointer + CountTrailingZeroBits(word);
      return index < limit ? index : kNotFound;
    }
    if (++word_index >= NumWords())
      return kNotFound;
    word = WordAt(word_index) ^ flip;
  }
}

void BitVector::Merge(const BitVector& other) {
  if (IsInline() && other.IsInline()) {
    bits_or_pointer_ |= other.bits_or_pointer_;
    return;
  }
  EnsureSize(other.size());
  uintptr_t* bits = Bits();
  for (wtf_size_t i = 0; i < other.NumWords(); ++i)
    bits[i] |= other.WordAt(i);
}

void BitVector::Filter(const BitVector& other) {
  uintptr_t* bits = Bits();
  const uintptr_t keep_marker = IsInline() ? kInlineMarker : 0;
  for (wtf_size_t i = 0; i < NumWords(); ++i)
    bits[i] &= other.WordAt(i) | keep_marker;
}

void BitVector::Exclude(const BitVector& other) {
  uintptr_t* bits = Bits();
  wtf_size_t words = std::min(NumWords(), other.NumWords());
  for (wtf_size_t i = 0; i < words; ++i)
    bits[i] &= ~other.WordAt(i);  // WordAt 已去掉标记位，因此内联标记不会被清除
}

bool BitVector::operator==(const BitVector& other) const {
  if (IsInline() && other.IsInline())
    return bits_or_pointer_ == other.bits_or_pointer_;
  wtf_size_t words = std::max(NumWords(), other.NumWords());
  for (wtf_size_t i = 0; i < words; ++i) {
    if (WordAt(i) != other.WordAt(i))
      return false;
  }
  return true;
}

}  // namespace WTF
