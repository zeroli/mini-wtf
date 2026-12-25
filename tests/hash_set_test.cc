#include <memory>
#include <random>
#include <string>
#include <unordered_set>
#include <vector>

#include "check_helper.h"
#include "mini_test.h"
#include "wtf/hash_set.h"
#include "wtf/ref_counted.h"
#include "wtf/text/string_hasher.h"

namespace {

struct Node : RefCounted<Node> {
  static int live;
  Node() { ++live; }
  ~Node() { --live; }
};
int Node::live = 0;

struct Tracked {
  static int live;
  explicit Tracked(int v) : value(v) { ++live; }
  ~Tracked() { --live; }
  int value;
};
int Tracked::live = 0;

// 自定义类：含 std::string，不可 memcpy 重定位；空值为 ""，墓碑用标志位表示。
class Name {
 public:
  Name() = default;
  explicit Name(std::string s) : s_(std::move(s)) {}
  explicit Name(WTF::HashTableDeletedValueType) : deleted_(true) {}
  bool IsHashTableDeletedValue() const { return deleted_; }
  const std::string& str() const { return s_; }
  bool operator==(const Name& o) const { return s_ == o.s_ && deleted_ == o.deleted_; }

 private:
  std::string s_;
  bool deleted_ = false;
};

}  // namespace

namespace WTF {
template <>
struct HashTraits<Name> : SimpleClassHashTraits<Name> {
  static constexpr bool kEmptyValueIsZero = false;  // std::string 的空状态不是全 0
  static unsigned GetHash(const Name& n) {
    return StringHasher::ComputeHash(reinterpret_cast<const LChar*>(n.str().data()),
                                     static_cast<unsigned>(n.str().size()));
  }
};
}  // namespace WTF

TEST(HashSet, InsertContainsErase) {
  HashSet<int> set;
  EXPECT_TRUE(set.empty());
  EXPECT_EQ(set.Capacity(), 0u);  // 惰性分配
  auto r = set.insert(42);
  EXPECT_TRUE(r.is_new_entry);
  EXPECT_EQ(*r.stored_value, 42);
  EXPECT_FALSE(set.insert(42).is_new_entry);
  EXPECT_EQ(set.size(), 1u);
  EXPECT_EQ(set.Capacity(), 8u);
  EXPECT_TRUE(set.Contains(42));
  EXPECT_FALSE(set.Contains(7));
  EXPECT_TRUE(set.find(7) == set.end());
  EXPECT_EQ(*set.find(42), 42);
  set.erase(42);
  EXPECT_FALSE(set.Contains(42));
  EXPECT_TRUE(set.empty());
  set.erase(42);  // 删除不存在的键是无操作
}

TEST(HashSet, LoadFactorAndPowerOfTwoCapacity) {
  HashSet<int> set;
  for (int i = 1; i <= 1000; ++i) {
    set.insert(i);
    ASSERT_TRUE(WTF::IsPowerOfTwo(set.Capacity()));
    ASSERT_LT(set.size() * 2, set.Capacity());  // 装载因子始终 < 1/2
  }
  EXPECT_EQ(set.Capacity(), 2048u);
}

TEST(HashSet, TombstonesAreReusedAndShrink) {
  HashSet<int> set;
  for (int i = 1; i <= 100; ++i)
    set.insert(i);
  wtf_size_t cap = set.Capacity();
  EXPECT_EQ(cap, 256u);
  for (int i = 1; i <= 50; ++i)
    set.erase(i);
  EXPECT_EQ(set.DeletedCountForTesting(), 50u);  // 删除只留墓碑，不搬动元素
  EXPECT_EQ(set.Capacity(), cap);
  for (int i = 1; i <= 50; ++i)
    set.insert(i);  // 再插回来：优先复用墓碑
  EXPECT_LT(set.DeletedCountForTesting(), 50u);
  EXPECT_EQ(set.Capacity(), cap);
  // 删到 1/6 以下：缩容，墓碑随重哈希清空。
  for (int i = 1; i <= 90; ++i)
    set.erase(i);
  EXPECT_LT(set.Capacity(), cap);
  EXPECT_EQ(set.DeletedCountForTesting(), 0u);
  for (int i = 91; i <= 100; ++i)
    EXPECT_TRUE(set.Contains(i));
}

TEST(HashSet, ChurnRehashesInPlace) {
  // 元素数保持 ~20，但不断插入新键、删除旧键：墓碑会堆积，
  // 触发"原地重哈希"而不是无限扩容。
  HashSet<int> set;
  for (int i = 1; i <= 20; ++i)
    set.insert(i);
  wtf_size_t max_cap = 0;
  for (int i = 21; i < 100000; ++i) {
    set.insert(i);
    set.erase(i - 20);
    max_cap = std::max(max_cap, set.Capacity());
  }
  EXPECT_EQ(set.size(), 20u);
  EXPECT_LE(max_cap, 128u);
}

TEST(HashSet, MatchesStdUnorderedSetRandomized) {
  std::mt19937 rng(7);
  HashSet<unsigned> set;
  std::unordered_set<unsigned> ref;
  for (int step = 0; step < 50000; ++step) {
    unsigned key = rng() % 3000 + 1;
    switch (rng() % 3) {
      case 0:
        ASSERT_EQ(set.insert(key).is_new_entry, ref.insert(key).second);
        break;
      case 1:
        set.erase(key);
        ref.erase(key);
        break;
      default:
        ASSERT_EQ(set.Contains(key), ref.count(key) == 1);
    }
    ASSERT_EQ(set.size(), ref.size());
  }
  wtf_size_t iterated = 0;
  for (unsigned v : set) {
    ASSERT_EQ(ref.count(v), 1u);
    ++iterated;
  }
  EXPECT_EQ(iterated, set.size());
}

TEST(HashSet, ZeroKeyWithCustomTraits) {
  HashSet<int, WTF::IntWithZeroKeyHashTraits<int>> set;
  set.insert(0);
  set.insert(-1);
  EXPECT_TRUE(set.Contains(0));
  EXPECT_TRUE(set.Contains(-1));
  EXPECT_FALSE(set.Contains(1));
  EXPECT_EQ(set.size(), 2u);
}

TEST(HashSet, RefPtrPeekLookupAndTake) {
  Node::live = 0;
  {
    HashSet<scoped_refptr<Node>> set;
    std::vector<Node*> raw;
    for (int i = 0; i < 100; ++i) {
      auto n = WTF::MakeRefCounted<Node>();
      raw.push_back(n.get());
      set.insert(std::move(n));
    }
    EXPECT_EQ(Node::live, 100);
    for (Node* p : raw) {
      ASSERT_TRUE(set.Contains(p));  // 用裸指针查找，不改变引用计数
      ASSERT_TRUE(p->HasOneRef());
    }
    scoped_refptr<Node> taken = set.Take(raw[0]);
    EXPECT_EQ(taken.get(), raw[0]);
    EXPECT_TRUE(taken->HasOneRef());
    EXPECT_FALSE(set.Contains(raw[0]));
    set.erase(raw[1]);
    EXPECT_EQ(Node::live, 99);
  }
  EXPECT_EQ(Node::live, 0);
}

TEST(HashSet, UniquePtrOwnership) {
  Tracked::live = 0;
  {
    HashSet<std::unique_ptr<Tracked>> set;
    Tracked* keep = nullptr;
    for (int i = 0; i < 50; ++i) {
      auto t = std::make_unique<Tracked>(i);
      if (i == 10)
        keep = t.get();
      set.insert(std::move(t));
    }
    EXPECT_EQ(Tracked::live, 50);
    std::unique_ptr<Tracked> owned = set.Take(keep);
    EXPECT_EQ(owned->value, 10);
    EXPECT_EQ(Tracked::live, 50);
    for (int i = 0; i < 40; ++i)
      set.erase(set.begin());  // 删除触发缩容，元素被 memcpy 搬运
    EXPECT_EQ(Tracked::live, 10);
    EXPECT_EQ(set.size(), 9u);
  }
  EXPECT_EQ(Tracked::live, 0);
}

TEST(HashSet, NonRelocatableClassType) {
  HashSet<Name> set;
  for (int i = 0; i < 200; ++i)
    set.insert(Name("name" + std::to_string(i)));
  EXPECT_EQ(set.size(), 200u);
  EXPECT_TRUE(set.Contains(Name("name123")));
  for (int i = 0; i < 150; ++i)
    set.erase(Name("name" + std::to_string(i)));
  EXPECT_FALSE(set.Contains(Name("name3")));
  EXPECT_TRUE(set.Contains(Name("name199")));

  HashSet<Name> copy = set;
  EXPECT_TRUE(copy == set);
  HashSet<Name> moved = std::move(copy);
  EXPECT_TRUE(copy.empty());
  EXPECT_EQ(moved.size(), 50u);
}

TEST(HashSet, InitializerListAndEquality) {
  HashSet<int> a = {1, 2, 3, 4};
  HashSet<int> b = {4, 3, 2, 1};
  EXPECT_TRUE(a == b);
  b.insert(5);
  EXPECT_TRUE(a != b);
  a.swap(b);
  EXPECT_EQ(a.size(), 5u);
  EXPECT_EQ(b.size(), 4u);
}

TEST(HashSet, ReserveAvoidsRehash) {
  HashSet<int> set;
  set.ReserveCapacityForSize(1000);
  wtf_size_t cap = set.Capacity();
  for (int i = 1; i <= 1000; ++i)
    set.insert(i);
  EXPECT_EQ(set.Capacity(), cap);
}

#if WTF_DCHECK_IS_ON
TEST(HashSet, DchecksOnEmptyOrDeletedKey) {
  HashSet<int> set;
  EXPECT_CHECK_DEATH(set.insert(0));   // 0 是空值
  EXPECT_CHECK_DEATH(set.insert(-1));  // -1 是墓碑
  EXPECT_CHECK_DEATH(set.Contains(0));
}

TEST(HashSet, DchecksIteratorInvalidation) {
  HashSet<int> set = {1, 2, 3};
  auto it = set.begin();
  set.insert(4);
  EXPECT_CHECK_DEATH(*it);
}
#endif
