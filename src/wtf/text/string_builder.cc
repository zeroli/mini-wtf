#include "wtf/text/string_builder.h"

#include <algorithm>

#include "wtf/checked_numeric.h"
#include "wtf/dtoa.h"
#include "wtf/text/integer_to_string_conversion.h"
#include "wtf/text/unicode.h"

namespace WTF {

namespace {

// 首次建缓冲区时的容量：至少能放下"已有内容 + 本次追加"，且不小于内联容量。
wtf_size_t InitialBufferSize(wtf_size_t length, wtf_size_t added_size) {
  CheckedNumeric<wtf_size_t> size = length;
  size += added_size;
  return std::max(size.ValueOrDie(), StringBuilder::kInlineBufferSize);
}

}  // namespace

// ---------------------------------------------------------------------------
// 缓冲区管理
// ---------------------------------------------------------------------------

void StringBuilder::CreateBuffer8(wtf_size_t added_size) {
  DCHECK(!has_buffer_);
  DCHECK(is_8bit_);
  new (&buffer8_) Buffer8();
  has_buffer_ = true;
  buffer8_.ReserveInitialCapacity(InitialBufferSize(length_, added_size));
  // 把单字符串快路径中保存的内容搬进缓冲区。
  if (length_)
    buffer8_.Append(string_.Characters8(), length_);
  // string_ 暂不清空：此刻它与缓冲区内容一致，仍是合法的 ToString() 缓存；
  // 由调用方在追加完成后再清空。这保证了 Append(builder.View()) 这类
  // "源数据就在 string_ 里"的追加不会读到已释放的内存。
}

void StringBuilder::CreateBuffer16(wtf_size_t added_size) {
  DCHECK(is_8bit_ || !has_buffer_);
  // 先在局部建好 16 位缓冲区并拷入已有内容（8 位缓冲区或 string_），再替换 union 成员。
  Buffer16 buffer16;
  buffer16.ReserveInitialCapacity(InitialBufferSize(length_, added_size));
  if (length_) {
    if (has_buffer_)
      buffer16.Append(buffer8_.data(), length_);  // LChar -> UChar 逐个加宽
    else if (string_.Is8Bit())
      buffer16.Append(string_.Characters8(), length_);
    else
      buffer16.Append(string_.Characters16(), length_);
  }
  ClearBuffer();
  new (&buffer16_) Buffer16(std::move(buffer16));
  has_buffer_ = true;
  is_8bit_ = false;
  // 同 CreateBuffer8：string_ 由调用方在追加后清空。
}

void StringBuilder::ClearBuffer() {
  if (!has_buffer_)
    return;
  if (is_8bit_)
    buffer8_.~Buffer8();
  else
    buffer16_.~Buffer16();
  has_buffer_ = false;
}

void StringBuilder::Clear() {
  ClearBuffer();
  string_ = String();
  length_ = 0;
  is_8bit_ = true;
}

wtf_size_t StringBuilder::Capacity() const {
  if (!has_buffer_)
    return 0;
  return is_8bit_ ? buffer8_.capacity() : buffer16_.capacity();
}

void StringBuilder::ReserveCapacity(wtf_size_t new_capacity) {
  if (!has_buffer_) {
    if (is_8bit_)
      CreateBuffer8(new_capacity > length_ ? new_capacity - length_ : 0);
    else
      CreateBuffer16(new_capacity > length_ ? new_capacity - length_ : 0);
    return;
  }
  if (is_8bit_)
    buffer8_.reserve(new_capacity);
  else
    buffer16_.reserve(new_capacity);
}

void StringBuilder::Reserve16BitCapacity(wtf_size_t new_capacity) {
  if (is_8bit_ || !has_buffer_)
    CreateBuffer16(new_capacity > length_ ? new_capacity - length_ : 0);
  else
    buffer16_.reserve(new_capacity);
}

void StringBuilder::Resize(wtf_size_t new_length) {
  CHECK_LE(new_length, length_);
  if (new_length == length_)
    return;
  if (!has_buffer_) {
    // 快路径下内容就是 string_：取前缀即可（Substring 对整串会零拷贝）。
    string_ = string_.Substring(0, new_length);
  } else {
    string_ = String();
    if (is_8bit_)
      buffer8_.Shrink(new_length);
    else
      buffer16_.Shrink(new_length);
  }
  length_ = new_length;
}

// ---------------------------------------------------------------------------
// 追加
// ---------------------------------------------------------------------------

void StringBuilder::Append(const String& string) {
  if (string.empty())
    return;
  // 单字符串快路径：空 builder 且未预留缓冲区时，直接共享 StringImpl（只 +1 引用计数）。
  if (!length_ && !has_buffer_) {
    string_ = string;
    length_ = string.length();
    is_8bit_ = string.Is8Bit();
    return;
  }
  Append(StringView(string));
}

void StringBuilder::Append(const StringView& string) {
  wtf_size_t length = string.length();
  if (!length)
    return;
  if (is_8bit_ && string.Is8Bit()) {
    EnsureBuffer8(length);
    buffer8_.Append(string.Characters8(), length);
  } else {
    // 追加 16 位内容会把整个 builder 升级为 16 位（与 Blink 一致：不扫描内容是否全 <= 0xFF）。
    EnsureBuffer16(length);
    if (string.Is8Bit())
      buffer16_.Append(string.Characters8(), length);
    else
      buffer16_.Append(string.Characters16(), length);
  }
  string_ = String();
  length_ += length;
}

void StringBuilder::Append(const StringBuilder& other) {
  if (other.empty())
    return;
  if (!other.has_buffer_) {
    Append(other.string_);  // 对方也是单字符串：仍可能走共享快路径
    return;
  }
  Append(other.View());
}

void StringBuilder::Append(LChar c) {
  if (is_8bit_) {
    EnsureBuffer8(1);
    buffer8_.push_back(c);
  } else {
    EnsureBuffer16(1);
    buffer16_.push_back(c);
  }
  string_ = String();
  ++length_;
}

void StringBuilder::Append(UChar c) {
  if (is_8bit_ && c <= 0xFF) {
    Append(static_cast<LChar>(c));
    return;
  }
  EnsureBuffer16(1);
  buffer16_.push_back(c);
  string_ = String();
  ++length_;
}

void StringBuilder::AppendCodePoint(UChar32 code_point) {
  if (unicode::IsBMP(code_point)) {
    Append(static_cast<UChar>(code_point));
    return;
  }
  Append(unicode::LeadSurrogate(code_point));
  Append(unicode::TrailSurrogate(code_point));
}

template <typename IntegerType>
void StringBuilder::AppendInteger(IntegerType value) {
  IntegerToStringConverter<IntegerType> converter(value);
  Append(converter.View());
}

void StringBuilder::AppendNumber(int value) {
  AppendInteger(value);
}
void StringBuilder::AppendNumber(unsigned value) {
  AppendInteger(value);
}
void StringBuilder::AppendNumber(int64_t value) {
  AppendInteger(value);
}
void StringBuilder::AppendNumber(uint64_t value) {
  AppendInteger(value);
}

void StringBuilder::AppendNumber(double value) {
  NumberToStringBuffer buffer;
  size_t length = NumberToString(value, buffer);
  Append(StringView(buffer, static_cast<wtf_size_t>(length)));
}

// ---------------------------------------------------------------------------
// 输出
// ---------------------------------------------------------------------------

StringView StringBuilder::View() const {
  if (!has_buffer_)
    return string_.IsNull() ? StringView("", 0) : StringView(string_);
  if (is_8bit_)
    return StringView(buffer8_.data(), length_);
  return StringView(buffer16_.data(), length_);
}

String StringBuilder::ToString() {
  if (!length_)
    return StringImpl::Empty();  // 空 builder 返回空串而不是 null
  if (string_.IsNull()) {
    DCHECK(has_buffer_);
    // 缓冲区是 Vector，不是 StringImpl，所以这里有一次拷贝；结果缓存起来，重复调用不再拷贝。
    string_ = is_8bit_ ? String(buffer8_.data(), length_) : String(buffer16_.data(), length_);
  }
  return string_;
}

AtomicString StringBuilder::ToAtomicString() {
  if (!length_)
    return EmptyAtom();
  // 已有 String（快路径或缓存）时原子化它（可能零拷贝放进表）；
  // 否则直接用缓冲区查表，命中时不分配任何 String。
  if (!string_.IsNull())
    return AtomicString(string_);
  return AtomicString(View());
}

String StringBuilder::ReleaseString() {
  String result = ToString();
  Clear();
  return result;
}

String StringBuilder::Substring(wtf_size_t start, wtf_size_t length) const {
  if (start >= length_)
    return StringImpl::Empty();
  length = std::min(length, length_ - start);
  if (!has_buffer_)
    return string_.Substring(start, length);
  return String(StringView(View(), start, length));
}

UChar StringBuilder::operator[](wtf_size_t i) const {
  DCHECK_LT(i, length_);
  if (!has_buffer_)
    return string_[i];
  return is_8bit_ ? buffer8_.data()[i] : buffer16_.data()[i];
}

const LChar* StringBuilder::Characters8() const {
  DCHECK(is_8bit_);
  if (!has_buffer_)
    return string_.Characters8();
  return buffer8_.data();
}

const UChar* StringBuilder::Characters16() const {
  DCHECK(!is_8bit_);
  if (!has_buffer_)
    return string_.Characters16();
  return buffer16_.data();
}

}  // namespace WTF
