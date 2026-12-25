#include "wtf/text/atomic_string_table.h"

#include "wtf/allocator/partitions.h"
#include "wtf/std_lib_extras.h"
#include "wtf/text/ascii_fast_path.h"
#include "wtf/text/string_hasher.h"
#include "wtf/text/utf8.h"
#include "wtf/thread_specific.h"
#include "wtf/vector.h"

namespace WTF {

namespace {

// ---------------------------------------------------------------------------
// HashTranslator：让哈希表直接用"字符缓冲区"或"UTF-8 字节"做键来查找。
// 只有确实需要插入时（Translate）才创建 StringImpl。
//
// Translate 创建的 StringImpl 引用计数为 1，这一个引用"借给"调用方：
// AddWithTranslator 对新条目做 AdoptRef，对已有条目则正常 +1。
// ---------------------------------------------------------------------------

template <typename CharType>
struct HashedBuffer {
  const CharType* chars;
  wtf_size_t length;
  unsigned hash;
};

struct BufferTranslator {
  template <typename CharType>
  static unsigned GetHash(const HashedBuffer<CharType>& buf) {
    return buf.hash;
  }
  template <typename CharType>
  static bool Equal(StringImpl* const& s, const HashedBuffer<CharType>& buf) {
    return WTF::Equal(s, buf.chars, buf.length);
  }
  static void Translate(StringImpl*& location, const HashedBuffer<LChar>& buf) {
    location = StringImpl::Create(buf.chars, buf.length).release();
    location->SetHash(buf.hash);
    location->SetIsAtomic();
  }
  static void Translate(StringImpl*& location, const HashedBuffer<UChar>& buf) {
    // 16 位输入若全部 <= 0xFF，也存成 8 位，节省一半内存。
    location = StringImpl::Create8BitIfPossible(buf.chars, buf.length).release();
    location->SetHash(buf.hash);
    location->SetIsAtomic();
  }
};

struct HashedUTF8 {
  const char* begin;
  const char* end;
  unsigned utf16_length;
  unsigned hash;
};

struct UTF8Translator {
  static unsigned GetHash(const HashedUTF8& buf) { return buf.hash; }
  static bool Equal(StringImpl* const& s, const HashedUTF8& buf) {
    if (s->length() != buf.utf16_length)
      return false;
    // 长度相等且全 ASCII 时，UTF-8 与 Latin-1 逐字节相同，可直接 memcmp。
    if (s->Is8Bit()) {
      const LChar* c = s->Characters8();
      return unicode::EqualLatin1WithUTF8(c, c + s->length(), buf.begin, buf.end);
    }
    const UChar* c = s->Characters16();
    return unicode::EqualUTF16WithUTF8(c, c + s->length(), buf.begin, buf.end);
  }
  static void Translate(StringImpl*& location, const HashedUTF8& buf) {
    Vector<UChar> utf16(buf.utf16_length);
    const char* source = buf.begin;
    UChar* target = utf16.data();
    unicode::ConversionResult result = unicode::ConvertUTF8ToUTF16(
        &source, buf.end, &target, utf16.data() + utf16.size(), nullptr, /*strict=*/true);
    DCHECK_EQ(result, unicode::kConversionOK);
    DCHECK_EQ(target, utf16.data() + utf16.size());
    location = StringImpl::Create8BitIfPossible(utf16.data(), utf16.size()).release();
    location->SetHash(buf.hash);
    location->SetIsAtomic();
  }
};

// 用已有 StringImpl 查找（例如原子化一个普通 String）。命中失败时直接把它放进表里，
// 不拷贝字符——这是 AtomicString(String) 的零拷贝路径。表不持有引用，所以这里不 AddRef。
struct ImplTranslator {
  static unsigned GetHash(StringImpl* s) { return s->GetHash(); }
  static bool Equal(StringImpl* const& a, StringImpl* b) { return WTF::Equal(a, b); }
  static void Translate(StringImpl*& location, StringImpl* s) {
    s->SetIsAtomic();
    location = s;
  }
};

struct ViewTranslator {
  static unsigned GetHash(const StringView& v) { return v.GetHash(); }
  static bool Equal(StringImpl* const& s, const StringView& v) {
    return EqualStringView(StringView(s), v);
  }
};

}  // namespace

AtomicStringTable::AtomicStringTable() {
  // 静态空串在每张表中都存在；它的 IsAtomic 标志一旦设置就不再清除。
  StringImpl* empty = StringImpl::Empty();
  empty->SetIsAtomic();
  table_.insert(empty);
}

AtomicStringTable::~AtomicStringTable() {
  // 线程退出时表被销毁，但可能仍有 AtomicString 存活（如泄漏或静态对象）。
  // 清除其原子标志，使其将来销毁时不再访问已经不存在的表。
  for (StringImpl* s : table_) {
    if (!s->IsStatic())
      s->UnsetIsAtomic();
  }
}

AtomicStringTable& AtomicStringTable::Instance() {
  // ThreadSpecific 本身永不销毁（槽号不回收）；每个线程的表在线程退出时销毁。
  DEFINE_STATIC_LOCAL(ThreadSpecific<AtomicStringTable>, tables, ());
  return *tables;
}

template <typename Translator, typename Key>
scoped_refptr<StringImpl> AtomicStringTable::AddWithTranslator(Key&& key) {
  auto result = table_.template AddWithTranslator<Translator>(std::forward<Key>(key));
  StringImpl* s = *result.stored_value;
  if (result.is_new_entry)
    return AdoptRef(s);  // Translate 已经交出了一个引用
  return scoped_refptr<StringImpl>(s);
}

scoped_refptr<StringImpl> AtomicStringTable::Add(StringImpl* string) {
  if (!string)
    return nullptr;
  if (string->IsAtomic())
    return string;  // 快路径：已经是原子串
  if (!string->length())
    return StringImpl::Empty();
  // 与其他 Translator 不同：string 已经有主人，不需要（也不能）AdoptRef，正常 +1 即可。
  auto result = table_.template AddWithTranslator<ImplTranslator>(string);
  return scoped_refptr<StringImpl>(*result.stored_value);
}

scoped_refptr<StringImpl> AtomicStringTable::Add(const LChar* chars, wtf_size_t length) {
  if (!chars)
    return nullptr;
  if (!length)
    return StringImpl::Empty();
  HashedBuffer<LChar> buf{chars, length, StringHasher::ComputeHashAndMaskTop8Bits(chars, length)};
  return AddWithTranslator<BufferTranslator>(buf);
}

scoped_refptr<StringImpl> AtomicStringTable::Add(const UChar* chars, wtf_size_t length) {
  if (!chars)
    return nullptr;
  if (!length)
    return StringImpl::Empty();
  HashedBuffer<UChar> buf{chars, length, StringHasher::ComputeHashAndMaskTop8Bits(chars, length)};
  return AddWithTranslator<BufferTranslator>(buf);
}

scoped_refptr<StringImpl> AtomicStringTable::AddUTF8(const char* begin, const char* end) {
  if (!begin)
    return nullptr;
  if (begin == end)
    return StringImpl::Empty();
  HashedUTF8 buf{begin, end, 0, 0};
  unsigned data_length = 0;
  // 一遍扫描同时得到：合法性、UTF-16 长度、以及与 StringImpl::GetHash 一致的哈希。
  buf.hash = unicode::CalculateStringHashAndLengthFromUTF8MaskingTop8Bits(begin, end, data_length,
                                                                          buf.utf16_length);
  if (!buf.hash)
    return nullptr;  // 非法 UTF-8
  return AddWithTranslator<UTF8Translator>(buf);
}

StringImpl* AtomicStringTable::WeakFind(const StringView& view) {
  if (view.IsNull())
    return nullptr;
  if (view.empty())
    return StringImpl::Empty();
  if (StringImpl* shared = view.SharedImpl(); shared && shared->IsAtomic())
    return shared;
  auto it = table_.template Find<ViewTranslator>(view);
  return it == table_.end() ? nullptr : *it;
}

void AtomicStringTable::Remove(StringImpl* string) {
  DCHECK(string->IsAtomic());
  DCHECK(!string->IsStatic());
  auto it = table_.find(string);
  // 表按内容查找；同一内容在表中只有一个实例，因此找到的必然就是它本身。
  DCHECK(it != table_.end());
  DCHECK_EQ(*it, string);
  table_.erase(it);
}

}  // namespace WTF
