// AtomicStringTable：每线程一张的字符串驻留表（对应 Blink wtf/text/atomic_string_table.h）。
//
// 表中存放的是"弱"的 StringImpl* 原始指针：表本身不持有引用。
//   - AtomicString 持有引用；最后一个引用释放时，StringImpl::Destroy() 发现 IsAtomic()，
//     先调用 Remove() 把自己从表中摘掉，再释放内存。
//   - 因此表中永远不会有悬空指针，也不会因为"表还引用着"而导致字符串永不释放。
//
// 为什么每线程一张而不是全局一张加锁？
//   StringImpl 的引用计数是非原子的，原子化字符串本来就不能跨线程共享；
//   每线程一张表在查找时无需任何同步（Blink 的主线程表承担了绝大部分工作）。
#ifndef WTF_TEXT_ATOMIC_STRING_TABLE_H_
#define WTF_TEXT_ATOMIC_STRING_TABLE_H_

#include "wtf/hash_set.h"
#include "wtf/text/string_impl.h"
#include "wtf/text/string_view.h"

namespace WTF {

class AtomicStringTable final {
  USING_FAST_MALLOC(AtomicStringTable);

 public:
  AtomicStringTable();
  ~AtomicStringTable();
  AtomicStringTable(const AtomicStringTable&) = delete;
  AtomicStringTable& operator=(const AtomicStringTable&) = delete;

  // 当前线程的表（首次访问时创建，线程退出时销毁）。
  static AtomicStringTable& Instance();

  // 原子化：若表中已有相同内容的字符串，返回它；否则把 string 本身放入表中。
  scoped_refptr<StringImpl> Add(StringImpl* string);
  // 从字符缓冲区原子化：命中时不分配。
  scoped_refptr<StringImpl> Add(const LChar* chars, wtf_size_t length);
  scoped_refptr<StringImpl> Add(const UChar* chars, wtf_size_t length);
  // 直接从 UTF-8 原子化：命中时既不分配也不转码。非法 UTF-8 返回 nullptr。
  scoped_refptr<StringImpl> AddUTF8(const char* begin, const char* end);

  // 只查找，不插入（Blink 的 WeakFind）：常用于"这个名字是否出现过"的判断。
  // 返回的指针不持有引用。
  StringImpl* WeakFind(const StringView& view);

  // 由 StringImpl::Destroy() 调用。
  void Remove(StringImpl* string);

  wtf_size_t size() const { return table_.size(); }

 private:
  // 表按"内容"而非指针哈希与比较。
  struct TableTraits : HashTraits<StringImpl*> {
    static unsigned GetHash(const StringImpl* s) { return s->GetHash(); }
    static bool Equal(const StringImpl* a, const StringImpl* b) { return WTF::Equal(a, b); }
    // Equal 会解引用指针，不能拿空值 / 墓碑来比较。
    static constexpr bool kSafeToCompareToEmptyOrDeleted = false;
  };

  template <typename Translator, typename Key>
  scoped_refptr<StringImpl> AddWithTranslator(Key&& key);

  HashSet<StringImpl*, TableTraits> table_;
};

}  // namespace WTF

#endif  // WTF_TEXT_ATOMIC_STRING_TABLE_H_
