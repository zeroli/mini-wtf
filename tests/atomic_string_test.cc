// AtomicString / AtomicStringTable 单元测试。
#include "wtf/text/atomic_string.h"

#include <thread>

#include "mini_test.h"
#include "wtf/allocator/partitions.h"
#include "wtf/hash_map.h"
#include "wtf/hash_set.h"

namespace WTF {
namespace {

size_t AllocationCount() {
  return Partitions::BufferPartition()->GetStats().allocation_count;
}

wtf_size_t TableSize() {
  return AtomicStringTable::Instance().size();
}

TEST(AtomicStringTest, SameContentSharesImpl) {
  static const UChar kDiv16[] = {'d', 'i', 'v'};
  AtomicString a("div");
  AtomicString b(String("div"));
  AtomicString c = AtomicString::FromUTF8("div");
  AtomicString d(kDiv16, 3);
  AtomicString e(StringView(StringView("xdivx"), 1, 3));
  EXPECT_EQ(a.Impl(), b.Impl());
  EXPECT_EQ(a.Impl(), c.Impl());
  EXPECT_EQ(a.Impl(), d.Impl());
  EXPECT_EQ(a.Impl(), e.Impl());
  EXPECT_TRUE(a.Impl()->IsAtomic());
  EXPECT_TRUE(d.Is8Bit());  // 16 位输入被收窄
  EXPECT_TRUE(a == d);
}

TEST(AtomicStringTest, NullAndEmpty) {
  AtomicString null_atom;
  EXPECT_TRUE(null_atom.IsNull());
  EXPECT_TRUE(null_atom == NullAtom());
  AtomicString empty("");
  EXPECT_FALSE(empty.IsNull());
  EXPECT_TRUE(empty.empty());
  EXPECT_EQ(empty.Impl(), StringImpl::Empty());
  EXPECT_TRUE(empty == EmptyAtom());
  EXPECT_TRUE(AtomicString(String("")) == EmptyAtom());
  EXPECT_TRUE(AtomicString(String()).IsNull());
  EXPECT_TRUE(AtomicString::FromUTF8("") == EmptyAtom());
}

TEST(AtomicStringTest, AtomizingStringIsZeroCopy) {
  String s = String::FromUTF8("zero-copy-candidate");
  StringImpl* original = s.Impl();
  EXPECT_FALSE(original->IsAtomic());
  TableSize();  // 先确保本线程的表已创建
  size_t before = AllocationCount();
  AtomicString a(s);
  EXPECT_EQ(AllocationCount(), before);  // 未命中时直接把 s 的 StringImpl 放进表里
  EXPECT_EQ(a.Impl(), original);
  EXPECT_TRUE(original->IsAtomic());

  // 另一个内容相同但独立分配的 String，原子化后得到表中的那个实例。
  String other = String::FromUTF8("zero-copy-candidate");
  EXPECT_NE(other.Impl(), original);
  EXPECT_EQ(AtomicString(other).Impl(), original);
}

TEST(AtomicStringTest, LookupHitDoesNotAllocate) {
  AtomicString keep("hit-test-name");
  size_t before = AllocationCount();
  AtomicString a("hit-test-name");
  AtomicString b = AtomicString::FromUTF8("hit-test-name");
  EXPECT_EQ(AllocationCount(), before);
  EXPECT_EQ(a.Impl(), keep.Impl());
  EXPECT_EQ(b.Impl(), keep.Impl());
}

TEST(AtomicStringTest, RemovedFromTableWhenLastRefDies) {
  wtf_size_t base = TableSize();
  EXPECT_TRUE(AtomicString::WeakFind("ephemeral-atom").IsNull());
  {
    AtomicString a("ephemeral-atom");
    EXPECT_EQ(TableSize(), base + 1);
    EXPECT_EQ(AtomicString::WeakFind("ephemeral-atom").Impl(), a.Impl());
    // 普通 String 引用同一个 StringImpl，也会让它留在表中。
    String keep = a;
    a = AtomicString();
    EXPECT_EQ(TableSize(), base + 1);
    EXPECT_FALSE(AtomicString::WeakFind("ephemeral-atom").IsNull());
  }
  EXPECT_EQ(TableSize(), base);
  EXPECT_TRUE(AtomicString::WeakFind("ephemeral-atom").IsNull());
}

TEST(AtomicStringTest, FromUTF8) {
  AtomicString cjk = AtomicString::FromUTF8("\xE4\xB8\xAD\xE6\x96\x87");
  static const UChar kCjk[] = {0x4e2d, 0x6587};
  EXPECT_EQ(cjk.Impl(), AtomicString(kCjk, 2).Impl());
  EXPECT_FALSE(cjk.Is8Bit());

  // "café"：UTF-8 查找与 Latin-1 原子串命中同一个实例。
  AtomicString latin("caf\xE9");
  AtomicString from_utf8 = AtomicString::FromUTF8("caf\xC3\xA9");
  EXPECT_EQ(latin.Impl(), from_utf8.Impl());

  EXPECT_TRUE(AtomicString::FromUTF8("bad\xFF").IsNull());
  EXPECT_TRUE(AtomicString::FromUTF8(nullptr).IsNull());
  EXPECT_EQ(cjk.Utf8(), std::string("\xE4\xB8\xAD\xE6\x96\x87"));
}

TEST(AtomicStringTest, CaseConversion) {
  AtomicString lower("span");
  EXPECT_EQ(lower.LowerASCII().Impl(), lower.Impl());
  AtomicString upper("SPAN");
  AtomicString lowered = upper.LowerASCII();
  EXPECT_EQ(lowered.Impl(), lower.Impl());  // 结果仍是原子串，指向同一实例
  EXPECT_EQ(lower.UpperASCII().Impl(), upper.Impl());
  EXPECT_EQ(upper.UpperASCII().Impl(), upper.Impl());
}

TEST(AtomicStringTest, Comparisons) {
  AtomicString a("value");
  String s("value");
  EXPECT_TRUE(a == s);
  EXPECT_TRUE(s == a);
  EXPECT_TRUE(a == "value");
  EXPECT_TRUE("value" == a);
  EXPECT_TRUE(a != "other");
  EXPECT_TRUE(a != AtomicString("other"));
  const String& as_string = a;
  EXPECT_EQ(as_string.Impl(), a.Impl());
  StringView view = a;
  EXPECT_EQ(view.SharedImpl(), a.Impl());
  EXPECT_TRUE(a.StartsWith("val"));
  EXPECT_EQ(a.find('u'), 3u);
}

TEST(AtomicStringTest, AsHashKey) {
  HashMap<AtomicString, int> map;
  map.insert(AtomicString("href"), 1);
  map.insert(AtomicString("src"), 2);
  map.Set(AtomicString::FromUTF8("href"), 3);
  EXPECT_EQ(map.size(), 2u);
  EXPECT_EQ(map.at(AtomicString("href")), 3);
  map.erase(AtomicString("src"));
  EXPECT_FALSE(map.Contains(AtomicString("src")));

  HashSet<AtomicString> set;
  for (int i = 0; i < 500; ++i)
    set.insert(AtomicString(String::Number(i % 100)));
  EXPECT_EQ(set.size(), 100u);
}

TEST(AtomicStringTest, PerThreadTables) {
  AtomicString main_atom("thread-name");
  StringImpl* other_impl = nullptr;
  bool other_is_atomic = false;
  bool empty_shared = false;
  wtf_size_t other_size_before = 0;
  wtf_size_t other_size_during = 0;
  std::thread t([&] {
    other_size_before = AtomicStringTable::Instance().size();
    AtomicString atom("thread-name");
    other_impl = atom.Impl();
    other_is_atomic = atom.Impl()->IsAtomic();
    other_size_during = AtomicStringTable::Instance().size();
    empty_shared = AtomicString("") == EmptyAtom();
  });
  t.join();
  // 每个线程有自己的表：同样内容得到不同实例。
  EXPECT_NE(other_impl, main_atom.Impl());
  EXPECT_TRUE(other_is_atomic);
  EXPECT_EQ(other_size_during, other_size_before + 1);
  EXPECT_TRUE(empty_shared);
}

TEST(AtomicStringTest, OutlivesThreadTable) {
  // 线程退出时表被销毁；仍然存活的原子串被"去原子化"，之后可以在别处安全释放。
  AtomicString* leaked = nullptr;
  std::thread t([&] { leaked = new AtomicString("outlives-table"); });
  t.join();
  ASSERT_TRUE(leaked != nullptr);
  EXPECT_FALSE(leaked->Impl()->IsAtomic());
  EXPECT_TRUE(*leaked == "outlives-table");
  delete leaked;  // 不会访问已销毁的表
  EXPECT_TRUE(StringImpl::Empty()->IsAtomic());  // 静态空串的标志不会被清除
}

TEST(AtomicStringTest, NoLeaks) {
  wtf_size_t table_before = TableSize();  // 先确保本线程的表已创建（其桶数组也计入分配数）
  size_t before = AllocationCount();
  {
    Vector<AtomicString> names;
    for (int i = 0; i < 200; ++i) {
      names.push_back(AtomicString(String::Number(i)));
      names.push_back(AtomicString::FromUTF8("\xE4\xB8\xAD"));
    }
    HashMap<AtomicString, int> map;
    for (const AtomicString& n : names)
      map.Set(n.UpperASCII(), 1);
  }
  EXPECT_EQ(TableSize(), table_before);
  // allocation_count 是存活分配数：表扩容/收缩是一释放一分配，净变化为 0。
  EXPECT_EQ(AllocationCount(), before);
}

}  // namespace
}  // namespace WTF
