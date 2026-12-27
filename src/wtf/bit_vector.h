// BitVector：带"内联小位图"优化的可变长位向量（对应 Blink/WebKit wtf/bit_vector.h）。
//
// 绝大多数位向量很小（例如"某基本块用了哪些寄存器"、"选择器的哪些分支命中"）。
// BitVector 只占一个指针大小的字段 bits_or_pointer_，它有两种解释：
//
//   内联模式（最高位 = 1）：
//     | 1 | b62 b61 ... b1 b0 |        低 63 位直接就是位图，不分配任何内存
//
//   外联模式（最高位 = 0）：
//     | 0 | OutOfLineBits* >> 1 |      指针右移一位存放，保证最高位为 0
//          └─► [ num_bits | word0 word1 ... ]   一次 FastMalloc 分配
//
// 指针至少 2 字节对齐，最低位必为 0，因此右移一位不丢信息；取用时左移回来。
// 这是"指针标记（pointer tagging）"的典型用法：用指针中"不可能出现的位"区分两种表示。
#ifndef WTF_BIT_VECTOR_H_
#define WTF_BIT_VECTOR_H_

#include <cstdint>
#include <utility>

#include "wtf/allocator/allocator.h"
#include "wtf/assertions.h"
#include "wtf/wtf_size_t.h"

namespace WTF {

class BitVector {
  USING_FAST_MALLOC(BitVector);

 public:
  BitVector() : bits_or_pointer_(MakeInlineBits(0)) {}
  explicit BitVector(wtf_size_t num_bits) : BitVector() { EnsureSize(num_bits); }
  BitVector(const BitVector& other) : BitVector() { *this = other; }
  BitVector(BitVector&& other) noexcept : bits_or_pointer_(other.bits_or_pointer_) {
    other.bits_or_pointer_ = MakeInlineBits(0);
  }
  ~BitVector() {
    if (!IsInline())
      OutOfLineBits::Destroy(GetOutOfLineBits());
  }

  BitVector& operator=(const BitVector& other) {
    if (IsInline() && other.IsInline())
      bits_or_pointer_ = other.bits_or_pointer_;  // 快路径：拷贝一个字
    else
      AssignSlowCase(other);
    return *this;
  }
  BitVector& operator=(BitVector&& other) noexcept {
    std::swap(bits_or_pointer_, other.bits_or_pointer_);
    return *this;
  }

  // 当前可容纳的位数；内联模式下恒为 MaxInlineBits()。
  wtf_size_t size() const { return IsInline() ? MaxInlineBits() : GetOutOfLineBits()->num_bits(); }
  bool IsInline() const { return bits_or_pointer_ >> (kBitsInPointer - 1); }
  static constexpr wtf_size_t MaxInlineBits() { return kBitsInPointer - 1; }

  // 保证至少能容纳 num_bits 位（只增不减），新增的位为 0。
  void EnsureSize(wtf_size_t num_bits) {
    if (num_bits > size())
      ResizeOutOfLine(num_bits);
  }
  // 可增可减；缩小时被截掉的位清零，容量回到内联范围时释放堆内存。
  void Resize(wtf_size_t num_bits);
  void ClearAll();

  // Quick*：调用者保证 bit < size()（越界是 CHECK 失败而不是未定义行为）。
  bool QuickGet(wtf_size_t bit) const {
    CHECK_LT(bit, size());
    return (Bits()[bit / kBitsInPointer] & BitMask(bit)) != 0;
  }
  void QuickSet(wtf_size_t bit) {
    CHECK_LT(bit, size());
    Bits()[bit / kBitsInPointer] |= BitMask(bit);
  }
  void QuickClear(wtf_size_t bit) {
    CHECK_LT(bit, size());
    Bits()[bit / kBitsInPointer] &= ~BitMask(bit);
  }
  void QuickSet(wtf_size_t bit, bool value) { value ? QuickSet(bit) : QuickClear(bit); }

  // 越界读返回 false；越界写自动扩容（按倍数增长，摊还 O(1)）。
  bool Get(wtf_size_t bit) const { return bit < size() && QuickGet(bit); }
  void Set(wtf_size_t bit);
  void Set(wtf_size_t bit, bool value) { value ? Set(bit) : Clear(bit); }
  void Clear(wtf_size_t bit) {
    if (bit < size())
      QuickClear(bit);
  }

  // 置位的个数（popcount）。
  wtf_size_t BitCount() const;
  // 从 start 开始第一个值为 value 的位；找不到返回 kNotFound。按字扫描 + 计算尾随零。
  wtf_size_t FindBit(wtf_size_t start, bool value) const;

  // 集合运算：并、交、差。
  void Merge(const BitVector& other);    // this |= other
  void Filter(const BitVector& other);   // this &= other
  void Exclude(const BitVector& other);  // this &= ~other

  // 逻辑相等：只比较位的值，不比较容量（不存在的位视为 0）。
  bool operator==(const BitVector& other) const;
  bool operator!=(const BitVector& other) const { return !(*this == other); }

 private:
  static constexpr unsigned kBitsInPointer = sizeof(uintptr_t) * 8;
  static constexpr uintptr_t kInlineMarker = uintptr_t{1} << (kBitsInPointer - 1);

  static uintptr_t BitMask(wtf_size_t bit) { return uintptr_t{1} << (bit & (kBitsInPointer - 1)); }
  static uintptr_t MakeInlineBits(uintptr_t bits) {
    DCHECK(!(bits & kInlineMarker));
    return bits | kInlineMarker;
  }
  static constexpr wtf_size_t NumWordsFor(wtf_size_t num_bits) {
    return (num_bits + kBitsInPointer - 1) / kBitsInPointer;
  }

  // 头部 + 尾随的位数组，一次分配。alignas 保证尾随的 uintptr_t 数组对齐。
  class alignas(uintptr_t) OutOfLineBits {
   public:
    wtf_size_t num_bits() const { return num_bits_; }
    wtf_size_t NumWords() const { return NumWordsFor(num_bits_); }
    uintptr_t* Bits() { return reinterpret_cast<uintptr_t*>(this + 1); }
    const uintptr_t* Bits() const { return reinterpret_cast<const uintptr_t*>(this + 1); }

    static OutOfLineBits* Create(wtf_size_t num_bits);  // 所有位为 0
    static void Destroy(OutOfLineBits* bits);

   private:
    explicit OutOfLineBits(wtf_size_t num_bits) : num_bits_(num_bits) {}
    wtf_size_t num_bits_;
  };

  OutOfLineBits* GetOutOfLineBits() {
    DCHECK(!IsInline());
    return reinterpret_cast<OutOfLineBits*>(bits_or_pointer_ << 1);
  }
  const OutOfLineBits* GetOutOfLineBits() const {
    DCHECK(!IsInline());
    return reinterpret_cast<const OutOfLineBits*>(bits_or_pointer_ << 1);
  }
  void SetOutOfLineBits(OutOfLineBits* bits) {
    bits_or_pointer_ = reinterpret_cast<uintptr_t>(bits) >> 1;
    DCHECK(!IsInline());
  }

  // 内联模式下 Bits() 指向 bits_or_pointer_ 本身（第 63 位是标记，永远不会被 Quick* 访问到）。
  uintptr_t* Bits() { return IsInline() ? &bits_or_pointer_ : GetOutOfLineBits()->Bits(); }
  const uintptr_t* Bits() const {
    return IsInline() ? &bits_or_pointer_ : GetOutOfLineBits()->Bits();
  }
  wtf_size_t NumWords() const { return IsInline() ? 1 : GetOutOfLineBits()->NumWords(); }
  // 第 i 个字的"纯数据"（去掉内联标记；越界为 0）。
  uintptr_t WordAt(wtf_size_t i) const {
    if (i >= NumWords())
      return 0;
    return IsInline() ? bits_or_pointer_ & ~kInlineMarker : GetOutOfLineBits()->Bits()[i];
  }

  void ResizeOutOfLine(wtf_size_t num_bits);
  void AssignSlowCase(const BitVector& other);

  uintptr_t bits_or_pointer_;
};

}  // namespace WTF

using WTF::BitVector;

#endif  // WTF_BIT_VECTOR_H_
