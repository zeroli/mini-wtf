// WTF::StringImpl：WTF 字符串的不可变、引用计数的底层存储（对应 Blink wtf/text/string_impl.h）。
//
// 内存布局——头部与字符一次分配（"尾随分配"）：
//
//   +-----------+-----------+--------------------------+------------------------+
//   | ref_count | length    | hash(低 24 位)|flags(高 8)| 字符 LChar[] 或 UChar[] |
//   +-----------+-----------+--------------------------+------------------------+
//     4 字节      4 字节      4 字节（原子）              紧跟在对象之后
//
//  - 一次 malloc 而不是两次（头 + 缓冲区），少一次指针跳转，局部性更好；
//  - 8 位（Latin-1）/16 位（UTF-16）两种存储：绝大多数网页文本是 ASCII，8 位存储省一半内存；
//  - 哈希惰性计算并缓存在低 24 位；高 8 位是标志位，两者共用一个原子 uint32_t；
//  - 内容创建后不可变：可以安全地被多个 String 共享，"拷贝" String 只是 +1 引用计数。
//
// 静态字符串（空串等）永不销毁，AddRef/Release 对它们是空操作——因此可以被所有线程共享，
// 而普通 StringImpl 的引用计数不是原子的，只能在创建它的线程上使用（跨线程需 IsolatedCopy）。
#ifndef WTF_TEXT_STRING_IMPL_H_
#define WTF_TEXT_STRING_IMPL_H_

#include <atomic>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "wtf/assertions.h"
#include "wtf/ref_counted.h"
#include "wtf/text/ascii_ctype.h"
#include "wtf/text/string_hasher.h"
#include "wtf/text/wtf_uchar.h"
#include "wtf/wtf_size_t.h"

namespace WTF {

class StringImpl {
 public:
  StringImpl(const StringImpl&) = delete;
  StringImpl& operator=(const StringImpl&) = delete;

  // ---- 创建 ----
  // 长度为 0 时统一返回静态空串，不分配。
  static scoped_refptr<StringImpl> Create(const LChar* characters, wtf_size_t length);
  static scoped_refptr<StringImpl> Create(const UChar* characters, wtf_size_t length);
  static scoped_refptr<StringImpl> Create(const char* characters, wtf_size_t length) {
    return Create(reinterpret_cast<const LChar*>(characters), length);
  }
  // 若所有字符都 <= 0xFF，则创建 8 位字符串（省一半内存）。
  static scoped_refptr<StringImpl> Create8BitIfPossible(const UChar* characters, wtf_size_t length);
  // 先分配、由调用者填充字符（StringBuilder、大小写转换等避免二次拷贝）。
  static scoped_refptr<StringImpl> CreateUninitialized(wtf_size_t length, LChar*& data);
  static scoped_refptr<StringImpl> CreateUninitialized(wtf_size_t length, UChar*& data);

  // 静态空串：8 位与 16 位各一个。
  static StringImpl* Empty();
  static StringImpl* Empty16Bit();

  // ---- 基本属性 ----
  wtf_size_t length() const { return length_; }
  bool empty() const { return !length_; }
  bool Is8Bit() const { return LoadFlags() & kIs8Bit; }
  bool IsStatic() const { return LoadFlags() & kIsStatic; }

  const LChar* Characters8() const {
    DCHECK(Is8Bit());
    return reinterpret_cast<const LChar*>(this + 1);
  }
  const UChar* Characters16() const {
    DCHECK(!Is8Bit());
    return reinterpret_cast<const UChar*>(this + 1);
  }
  const void* Bytes() const { return this + 1; }
  wtf_size_t CharactersSizeInBytes() const {
    return length_ * (Is8Bit() ? sizeof(LChar) : sizeof(UChar));
  }

  UChar operator[](wtf_size_t i) const {
    DCHECK_LT(i, length_);
    return Is8Bit() ? Characters8()[i] : Characters16()[i];
  }

  // ---- 哈希：惰性计算，缓存在低 24 位 ----
  bool HasHash() const { return ExistingHash() != 0; }
  unsigned ExistingHash() const { return LoadFlags() & kHashMask; }
  unsigned GetHash() const {
    unsigned hash = ExistingHash();
    if (LIKELY(hash))
      return hash;
    return HashSlowCase();
  }
  // 调用方已经算好哈希（例如 AtomicStringTable 查找时）时直接写入，避免重复计算。
  void SetHash(unsigned hash) const {
    DCHECK(!HasHash());
    DCHECK(hash && !(hash & ~kHashMask));
    hash_and_flags_.fetch_or(hash, std::memory_order_relaxed);
    DCHECK_EQ(hash, HashSlowCaseForVerification());
  }

  // ---- 原子化标志（Step 14 AtomicString 使用） ----
  bool IsAtomic() const { return LoadFlags() & kIsAtomic; }
  void SetIsAtomic() const { hash_and_flags_.fetch_or(kIsAtomic, std::memory_order_relaxed); }
  void UnsetIsAtomic() const { hash_and_flags_.fetch_and(~kIsAtomic, std::memory_order_relaxed); }

  // ---- 缓存的内容属性 ----
  bool ContainsOnlyASCIIOrEmpty() const;
  // 不含 'A'..'Z'（LowerASCII() 可据此直接返回自身）。
  bool IsLowerASCII() const;

  // ---- 引用计数 ----
  void AddRef() const {
    if (IsStatic())
      return;
    ++ref_count_;
  }
  void Release() const {
    if (IsStatic())
      return;
    DCHECK_GT(ref_count_, 0u);
    if (--ref_count_ == 0)
      Destroy();
  }
  bool HasOneRef() const { return ref_count_ == 1 && !IsStatic(); }
  void Adopted() const {}  // 满足 WTF::AdoptRef 的接口要求
  unsigned RefCountForTesting() const { return ref_count_; }

  // ---- 简单操作（复杂算法见 Step 13） ----
  // 返回 [start, start + length) 的子串；覆盖整个字符串时直接共享自身。
  scoped_refptr<StringImpl> Substring(wtf_size_t start, wtf_size_t length) const;

  // 本对象（含尾随字符）的总字节数，用于内存统计。
  size_t SizeInBytesForTesting() const { return sizeof(StringImpl) + CharactersSizeInBytes(); }

 private:
  // hash_and_flags_ 的位布局
  static constexpr uint32_t kHashMask = (1u << 24) - 1;
  static constexpr uint32_t kIsAtomic = 1u << 24;
  static constexpr uint32_t kIs8Bit = 1u << 25;
  static constexpr uint32_t kIsStatic = 1u << 26;
  static constexpr uint32_t kAsciiPropertyCheckDone = 1u << 27;
  static constexpr uint32_t kContainsOnlyAscii = 1u << 28;
  static constexpr uint32_t kIsLowerAscii = 1u << 29;
  static_assert(StringHasher::kFlagCount == 8, "哈希必须恰好留出 8 个标志位");

  enum ConstructStaticEmptyTag { kConstructStaticEmpty };

  StringImpl(wtf_size_t length, bool is_8bit)
      : length_(length), hash_and_flags_(is_8bit ? kIs8Bit : 0) {}
  StringImpl(ConstructStaticEmptyTag, bool is_8bit)
      : length_(0),
        hash_and_flags_((is_8bit ? kIs8Bit : 0) | kIsStatic | kAsciiPropertyCheckDone |
                        kContainsOnlyAscii | kIsLowerAscii) {}
  ~StringImpl() = default;

  template <typename CharType>
  static scoped_refptr<StringImpl> CreateUninitializedImpl(wtf_size_t length, CharType*& data);
  template <typename CharType>
  static size_t AllocationSize(wtf_size_t length);

  uint32_t LoadFlags() const { return hash_and_flags_.load(std::memory_order_relaxed); }
  unsigned HashSlowCase() const;
  unsigned HashSlowCaseForVerification() const;
  void ComputeASCIIFlags() const;
  void Destroy() const;

  friend struct StaticEmptyStringImpl;

  mutable uint32_t ref_count_ = 1;
  const uint32_t length_;
  // 原子：静态字符串被多个线程共享时，多个线程可能同时惰性写入哈希/ASCII 标志。
  // 它们写入的值完全相同，用 fetch_or 合并即可，不需要锁。
  mutable std::atomic<uint32_t> hash_and_flags_;
};

static_assert(sizeof(StringImpl) == 12, "StringImpl 头部应为 12 字节");

// ---- 字符比较工具 ----

template <typename A, typename B>
inline bool EqualChars(const A* a, const B* b, wtf_size_t length) {
  if constexpr (sizeof(A) == sizeof(B)) {
    return !std::memcmp(a, b, length * sizeof(A));
  } else {
    for (wtf_size_t i = 0; i < length; ++i) {
      if (a[i] != b[i])
        return false;
    }
    return true;
  }
}

template <typename A, typename B>
inline bool EqualCharsIgnoringASCIICase(const A* a, const B* b, wtf_size_t length) {
  for (wtf_size_t i = 0; i < length; ++i) {
    if (ToASCIILower(a[i]) != ToASCIILower(b[i]))
      return false;
  }
  return true;
}

bool Equal(const StringImpl* a, const StringImpl* b);
bool Equal(const StringImpl* a, const LChar* b, wtf_size_t length);
bool Equal(const StringImpl* a, const UChar* b, wtf_size_t length);
bool EqualIgnoringASCIICase(const StringImpl* a, const StringImpl* b);

}  // namespace WTF

using WTF::StringImpl;

#endif  // WTF_TEXT_STRING_IMPL_H_
