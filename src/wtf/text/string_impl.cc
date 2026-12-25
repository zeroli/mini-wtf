#include "wtf/text/string_impl.h"

#include <algorithm>
#include <limits>
#include <new>

#include "wtf/allocator/partitions.h"
#include "wtf/text/ascii_fast_path.h"
#include "wtf/text/atomic_string_table.h"

namespace WTF {

// 静态空串的存储：用 alignas 的原始字节 + placement new，避免依赖全局构造顺序；
// 由函数内 static 保证线程安全的一次性初始化。永不析构（Blink 同样"故意泄漏"）。
struct StaticEmptyStringImpl {
  static StringImpl* Create(bool is_8bit, void* storage) {
    return new (storage) StringImpl(StringImpl::kConstructStaticEmpty, is_8bit);
  }
};

StringImpl* StringImpl::Empty() {
  alignas(StringImpl) static unsigned char storage[sizeof(StringImpl)];
  static StringImpl* impl = StaticEmptyStringImpl::Create(true, storage);
  return impl;
}

StringImpl* StringImpl::Empty16Bit() {
  alignas(StringImpl) static unsigned char storage[sizeof(StringImpl)];
  static StringImpl* impl = StaticEmptyStringImpl::Create(false, storage);
  return impl;
}

template <typename CharType>
size_t StringImpl::AllocationSize(wtf_size_t length) {
  // 溢出检查：长度过大时，头部 + 字符数 * 宽度可能回绕成一个很小的值，导致堆溢出。
  CHECK_LE(length, (std::numeric_limits<wtf_size_t>::max() - sizeof(StringImpl)) / sizeof(CharType));
  return sizeof(StringImpl) + static_cast<size_t>(length) * sizeof(CharType);
}

template <typename CharType>
scoped_refptr<StringImpl> StringImpl::CreateUninitializedImpl(wtf_size_t length, CharType*& data) {
  if (!length) {
    data = nullptr;
    return sizeof(CharType) == 1 ? Empty() : Empty16Bit();
  }
  void* memory = Partitions::BufferMalloc(AllocationSize<CharType>(length), "WTF::StringImpl");
  auto* impl = new (memory) StringImpl(length, sizeof(CharType) == 1);
  data = reinterpret_cast<CharType*>(impl + 1);
  return AdoptRef(impl);
}

scoped_refptr<StringImpl> StringImpl::CreateUninitialized(wtf_size_t length, LChar*& data) {
  return CreateUninitializedImpl(length, data);
}

scoped_refptr<StringImpl> StringImpl::CreateUninitialized(wtf_size_t length, UChar*& data) {
  return CreateUninitializedImpl(length, data);
}

scoped_refptr<StringImpl> StringImpl::Create(const LChar* characters, wtf_size_t length) {
  if (!characters || !length)
    return Empty();
  LChar* data;
  scoped_refptr<StringImpl> impl = CreateUninitialized(length, data);
  std::memcpy(data, characters, length);
  return impl;
}

scoped_refptr<StringImpl> StringImpl::Create(const UChar* characters, wtf_size_t length) {
  if (!characters || !length)
    return Empty16Bit();
  UChar* data;
  scoped_refptr<StringImpl> impl = CreateUninitialized(length, data);
  std::memcpy(data, characters, length * sizeof(UChar));
  return impl;
}

scoped_refptr<StringImpl> StringImpl::Create8BitIfPossible(const UChar* characters,
                                                           wtf_size_t length) {
  if (!characters || !length)
    return Empty();
  UChar ored = 0;
  for (wtf_size_t i = 0; i < length; ++i)
    ored |= characters[i];
  if (ored & 0xFF00)
    return Create(characters, length);
  LChar* data;
  scoped_refptr<StringImpl> impl = CreateUninitialized(length, data);
  CopyLCharsFromUCharSource(data, characters, length);
  return impl;
}

unsigned StringImpl::HashSlowCaseForVerification() const {
  return Is8Bit() ? StringHasher::ComputeHashAndMaskTop8Bits(Characters8(), length_)
                  : StringHasher::ComputeHashAndMaskTop8Bits(Characters16(), length_);
}

unsigned StringImpl::HashSlowCase() const {
  unsigned hash = HashSlowCaseForVerification();
  DCHECK(hash);
  DCHECK(!(hash & ~kHashMask));
  hash_and_flags_.fetch_or(hash, std::memory_order_relaxed);
  return hash;
}

void StringImpl::ComputeASCIIFlags() const {
  bool ascii;
  bool lower;
  if (Is8Bit()) {
    ascii = CharactersAreAllASCII(Characters8(), length_);
    lower = std::none_of(Characters8(), Characters8() + length_, IsASCIIUpper<LChar>);
  } else {
    ascii = CharactersAreAllASCII(Characters16(), length_);
    lower = std::none_of(Characters16(), Characters16() + length_, IsASCIIUpper<UChar>);
  }
  uint32_t flags = kAsciiPropertyCheckDone;
  if (ascii)
    flags |= kContainsOnlyAscii;
  if (lower)
    flags |= kIsLowerAscii;
  hash_and_flags_.fetch_or(flags, std::memory_order_relaxed);
}

bool StringImpl::ContainsOnlyASCIIOrEmpty() const {
  if (!(LoadFlags() & kAsciiPropertyCheckDone))
    ComputeASCIIFlags();
  return LoadFlags() & kContainsOnlyAscii;
}

bool StringImpl::IsLowerASCII() const {
  if (!(LoadFlags() & kAsciiPropertyCheckDone))
    ComputeASCIIFlags();
  return LoadFlags() & kIsLowerAscii;
}

scoped_refptr<StringImpl> StringImpl::Substring(wtf_size_t start, wtf_size_t length) const {
  if (start >= length_)
    return Is8Bit() ? Empty() : Empty16Bit();
  length = std::min(length, length_ - start);
  if (start == 0 && length == length_)
    return const_cast<StringImpl*>(this);
  if (Is8Bit())
    return Create(Characters8() + start, length);
  return Create(Characters16() + start, length);
}

void StringImpl::Destroy() const {
  DCHECK(!IsStatic());
  // 原子串在表中有一个弱指针，释放前必须先摘掉（必须在创建它的线程上，见 AtomicStringTable）。
  if (IsAtomic())
    AtomicStringTable::Instance().Remove(const_cast<StringImpl*>(this));
  this->~StringImpl();
  Partitions::BufferFree(const_cast<StringImpl*>(this));
}

// ---- 比较 ----

namespace {

template <typename CharType>
bool EqualToImpl(const StringImpl* a, const CharType* b, wtf_size_t length) {
  if (a->length() != length)
    return false;
  if (a->Is8Bit())
    return EqualChars(a->Characters8(), b, length);
  return EqualChars(a->Characters16(), b, length);
}

}  // namespace

bool Equal(const StringImpl* a, const StringImpl* b) {
  if (a == b)
    return true;
  if (!a || !b)
    return false;
  if (a->length() != b->length())
    return false;
  // 两边都已缓存哈希且不同，必然不等——O(1) 排除，无需逐字比较。
  if (a->HasHash() && b->HasHash() && a->ExistingHash() != b->ExistingHash())
    return false;
  if (b->Is8Bit())
    return EqualToImpl(a, b->Characters8(), b->length());
  return EqualToImpl(a, b->Characters16(), b->length());
}

bool Equal(const StringImpl* a, const LChar* b, wtf_size_t length) {
  if (!a)
    return !b;
  if (!b)
    return false;
  return EqualToImpl(a, b, length);
}

bool Equal(const StringImpl* a, const UChar* b, wtf_size_t length) {
  if (!a)
    return !b;
  if (!b)
    return false;
  return EqualToImpl(a, b, length);
}

bool EqualIgnoringASCIICase(const StringImpl* a, const StringImpl* b) {
  if (a == b)
    return true;
  if (!a || !b || a->length() != b->length())
    return false;
  wtf_size_t n = a->length();
  if (a->Is8Bit()) {
    if (b->Is8Bit())
      return EqualCharsIgnoringASCIICase(a->Characters8(), b->Characters8(), n);
    return EqualCharsIgnoringASCIICase(a->Characters8(), b->Characters16(), n);
  }
  if (b->Is8Bit())
    return EqualCharsIgnoringASCIICase(a->Characters16(), b->Characters8(), n);
  return EqualCharsIgnoringASCIICase(a->Characters16(), b->Characters16(), n);
}

}  // namespace WTF
