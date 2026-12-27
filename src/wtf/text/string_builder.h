// StringBuilder：高效地拼接字符串（对应 Blink wtf/text/string_builder.h）。
//
// String 不可变，反复 a = a + b 会产生 O(n²) 的拷贝。StringBuilder 在一个可增长的缓冲区里
// 追加字符，最后一次性生成 String。它的几个关键优化：
//
//  1. 单字符串快路径：只追加过一个 String 时不建缓冲区，ToString() 直接返回它（零拷贝）。
//  2. 8 位优先：缓冲区起初是 LChar；只有追加了 16 位内容才升级为 UChar（一次性拷贝）。
//  3. 内联缓冲区：两种缓冲区共用一个 union，各带 16 个字符的内联存储，短串完全不上堆。
//  4. ToString() 结果缓存：连续两次 ToString() 只生成一次 String。
//  5. AppendNumber 在栈上格式化数字，不产生临时 String。
#ifndef WTF_TEXT_STRING_BUILDER_H_
#define WTF_TEXT_STRING_BUILDER_H_

#include <new>

#include "wtf/text/atomic_string.h"
#include "wtf/text/wtf_string.h"
#include "wtf/vector.h"

namespace WTF {

class StringBuilder {
  DISALLOW_NEW();

 public:
  static constexpr wtf_size_t kInlineBufferSize = 16;

  StringBuilder() {}  // NOLINT：union 成员按需构造，不能 = default
  ~StringBuilder() { ClearBuffer(); }
  StringBuilder(const StringBuilder&) = delete;
  StringBuilder& operator=(const StringBuilder&) = delete;

  // ---- 追加 ----
  void Append(const StringView& string);
  // 对空 builder 追加 String 时直接共享它（单字符串快路径）。
  void Append(const String& string);
  void Append(const AtomicString& string) { Append(string.GetString()); }
  void Append(const StringBuilder& other);
  void Append(const char* chars) { Append(StringView(chars)); }
  void Append(const LChar* chars, wtf_size_t length) { Append(StringView(chars, length)); }
  void Append(const char* chars, wtf_size_t length) { Append(StringView(chars, length)); }
  void Append(const UChar* chars, wtf_size_t length) { Append(StringView(chars, length)); }
  void Append(UChar c);
  void Append(LChar c);
  void Append(char c) { Append(static_cast<LChar>(c)); }
  // 码点：超出 BMP 时追加代理对。
  void AppendCodePoint(UChar32 code_point);

  void AppendNumber(int value);
  void AppendNumber(unsigned value);
  void AppendNumber(int64_t value);
  void AppendNumber(uint64_t value);
  void AppendNumber(double value);

  // ---- 输出 ----
  // 结果会被缓存；之后若继续追加，缓存失效。
  String ToString();
  AtomicString ToAtomicString();
  // 返回结果并清空 builder。
  String ReleaseString();
  String Substring(wtf_size_t start, wtf_size_t length) const;

  // ---- 状态 ----
  wtf_size_t length() const { return length_; }
  bool empty() const { return !length_; }
  bool IsEmpty() const { return empty(); }
  bool Is8Bit() const { return is_8bit_; }
  // 当前缓冲区容量（无缓冲区时为 0）。
  wtf_size_t Capacity() const;
  void ReserveCapacity(wtf_size_t new_capacity);
  // 预知结果是 16 位时，直接建立 UChar 缓冲区，省去一次升级拷贝。
  void Reserve16BitCapacity(wtf_size_t new_capacity);
  // 只能缩短。
  void Resize(wtf_size_t new_length);
  void Clear();

  UChar operator[](wtf_size_t i) const;
  // 仅在 Is8Bit() / !Is8Bit() 时分别可用；builder 为空时可能返回 nullptr。
  const LChar* Characters8() const;
  const UChar* Characters16() const;
  StringView View() const;

 private:
  using Buffer8 = Vector<LChar, kInlineBufferSize>;
  using Buffer16 = Vector<UChar, kInlineBufferSize>;

  void CreateBuffer8(wtf_size_t added_size);
  void CreateBuffer16(wtf_size_t added_size);
  void EnsureBuffer8(wtf_size_t added_size) {
    DCHECK(is_8bit_);
    if (!has_buffer_)
      CreateBuffer8(added_size);
  }
  void EnsureBuffer16(wtf_size_t added_size) {
    if (is_8bit_ || !has_buffer_)
      CreateBuffer16(added_size);
  }
  void ClearBuffer();
  template <typename IntegerType>
  void AppendInteger(IntegerType value);

  // 无缓冲区时：string_ 就是全部内容（单字符串快路径）。
  // 有缓冲区时：string_ 是 ToString() 的缓存，追加时清空。
  String string_;
  union {
    Buffer8 buffer8_;
    Buffer16 buffer16_;
  };
  wtf_size_t length_ = 0;
  bool is_8bit_ = true;
  bool has_buffer_ = false;
};

}  // namespace WTF

using WTF::StringBuilder;

#endif  // WTF_TEXT_STRING_BUILDER_H_
