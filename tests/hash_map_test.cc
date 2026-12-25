#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <unordered_map>

#include "check_helper.h"
#include "mini_test.h"
#include "wtf/hash_counted_set.h"
#include "wtf/hash_map.h"
#include "wtf/hash_set.h"
#include "wtf/ref_counted.h"
#include "wtf/text/string_hasher.h"

namespace {

struct Node : RefCounted<Node> {};

struct Tracked {
  static int live;
  explicit Tracked(int v) : value(v) { ++live; }
  ~Tracked() { --live; }
  int value;
};
int Tracked::live = 0;

// 自带墓碑状态的字符串键；统计构造次数以验证异构查找不会构造临时键。
class Name {
 public:
  static int constructions;
  Name() = default;
  explicit Name(std::string s) : s_(std::move(s)) { ++constructions; }
  explicit Name(WTF::HashTableDeletedValueType) : deleted_(true) {}
  bool IsHashTableDeletedValue() const { return deleted_; }
  const std::string& str() const { return s_; }
  bool operator==(const Name& o) const { return s_ == o.s_ && deleted_ == o.deleted_; }

 private:
  std::string s_;
  bool deleted_ = false;
};
int Name::constructions = 0;

unsigned HashChars(std::string_view s) {
  return StringHasher::ComputeHash(reinterpret_cast<const LChar*>(s.data()),
                                   static_cast<unsigned>(s.size()));
}

// 用 std::string_view 在 Name 容器中查找/插入。
struct StringViewTranslator {
  static unsigned GetHash(std::string_view s) { return HashChars(s); }
  static bool Equal(const Name& stored, std::string_view s) {
    return !stored.IsHashTableDeletedValue() && stored.str() == s;
  }
  static void Translate(Name& location, std::string_view s) { location = Name(std::string(s)); }
};

// 大小写不敏感的查找：哈希与比较都先折叠成小写。
struct ASCIICaseInsensitiveTranslator {
  static char Lower(char c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
  static unsigned GetHash(std::string_view s) {
    StringHasher h;
    for (char c : s)
      h.AddCharacter(static_cast<UChar>(Lower(c)));
    return h.GetHash();
  }
  static bool Equal(const Name& stored, std::string_view s) {
    if (stored.str().size() != s.size())
      return false;
    for (size_t i = 0; i < s.size(); ++i) {
      if (Lower(stored.str()[i]) != Lower(s[i]))
        return false;
    }
    return true;
  }
};

}  // namespace

namespace WTF {
template <>
struct HashTraits<Name> : SimpleClassHashTraits<Name> {
  static constexpr bool kEmptyValueIsZero = false;
  static unsigned GetHash(const Name& n) { return HashChars(n.str()); }
};
}  // namespace WTF

TEST(HashMap, InsertDoesNotOverwriteButSetDoes) {
  HashMap<int, int> map;
  auto r = map.insert(1, 100);
  EXPECT_TRUE(r.is_new_entry);
  EXPECT_EQ(r.stored_value->key, 1);
  EXPECT_EQ(r.stored_value->value, 100);
  r = map.insert(1, 200);
  EXPECT_FALSE(r.is_new_entry);
  EXPECT_EQ(map.at(1), 100);
  EXPECT_FALSE(map.Set(1, 300).is_new_entry);
  EXPECT_EQ(map.at(1), 300);
  EXPECT_TRUE(map.Set(2, 400).is_new_entry);
  EXPECT_EQ(map.size(), 2u);
  EXPECT_EQ(map.at(3), 0);  // 不存在：返回空值，且不会插入
  EXPECT_EQ(map.size(), 2u);
  EXPECT_EQ(map.Take(2), 400);
  EXPECT_FALSE(map.Contains(2));
  map.erase(1);
  EXPECT_TRUE(map.empty());
}

TEST(HashMap, AddResultAllowsInPlaceUpdate) {
  // 经典用法：一次查找完成"不存在则插入，存在则累加"。
  HashMap<int, int> counts;
  int keys[] = {5, 3, 5, 5, 3, 9};
  for (int k : keys)
    ++counts.insert(k, 0).stored_value->value;
  EXPECT_EQ(counts.at(5), 3);
  EXPECT_EQ(counts.at(3), 2);
  EXPECT_EQ(counts.at(9), 1);
}

TEST(HashMap, MatchesStdUnorderedMapRandomized) {
  std::mt19937 rng(2024);
  HashMap<int, std::string> map;  // value 不可 memcpy，空值不是全 0
  std::unordered_map<int, std::string> ref;
  for (int step = 0; step < 30000; ++step) {
    int key = static_cast<int>(rng() % 2000) + 1;
    std::string value = "v" + std::to_string(step);
    switch (rng() % 4) {
      case 0:
        map.Set(key, value);
        ref[key] = value;
        break;
      case 1:
        ASSERT_EQ(map.insert(key, value).is_new_entry, ref.emplace(key, value).second);
        break;
      case 2:
        map.erase(key);
        ref.erase(key);
        break;
      default: {
        auto it = ref.find(key);
        ASSERT_EQ(map.at(key), it == ref.end() ? std::string() : it->second);
      }
    }
    ASSERT_EQ(map.size(), ref.size());
  }
  for (const auto& entry : map)
    ASSERT_EQ(entry.value, ref[entry.key]);
}

TEST(HashMap, UniquePtrValues) {
  Tracked::live = 0;
  {
    HashMap<int, std::unique_ptr<Tracked>> map;
    for (int i = 1; i <= 100; ++i)
      map.Set(i, std::make_unique<Tracked>(i));
    EXPECT_EQ(Tracked::live, 100);
    map.Set(1, std::make_unique<Tracked>(-1));  // 覆盖：旧值被销毁
    EXPECT_EQ(Tracked::live, 100);
    std::unique_ptr<Tracked> taken = map.Take(50);
    EXPECT_EQ(taken->value, 50);
    EXPECT_EQ(Tracked::live, 100);
    for (int i = 2; i <= 90; ++i)
      map.erase(i);  // 触发缩容，KeyValuePair<int, unique_ptr> 整体 memcpy 搬运
    EXPECT_EQ(Tracked::live, 12);  // 剩余 1 + 91..100 共 11 个，外加 taken
    EXPECT_EQ(map.find(1)->value->value, -1);
  }
  EXPECT_EQ(Tracked::live, 0);
}

TEST(HashMap, RefPtrKeysPeekLookup) {
  HashMap<scoped_refptr<Node>, int> map;
  auto a = WTF::MakeRefCounted<Node>();
  auto b = WTF::MakeRefCounted<Node>();
  map.Set(a, 1);
  map.Set(b, 2);
  EXPECT_EQ(map.at(a.get()), 1);  // 用裸指针查找
  EXPECT_EQ(map.at(b.get()), 2);
  EXPECT_FALSE(a->HasOneRef());
  map.erase(a.get());
  EXPECT_TRUE(a->HasOneRef());
  map.clear();
  EXPECT_TRUE(b->HasOneRef());
}

TEST(HashMap, IterationKeysValues) {
  HashMap<int, int> map = {{1, 10}, {2, 20}, {3, 30}};
  for (auto& entry : map)
    entry.value *= 2;  // 可以通过迭代器修改 value
  int key_sum = 0, value_sum = 0;
  for (int k : map.Keys())
    key_sum += k;
  for (int v : map.Values())
    value_sum += v;
  EXPECT_EQ(key_sum, 6);
  EXPECT_EQ(value_sum, 120);
  const auto& cmap = map;
  EXPECT_EQ(cmap.find(2)->value, 40);

  HashMap<int, int> copy = map;
  EXPECT_TRUE(copy == map);
  copy.Set(3, 0);
  EXPECT_TRUE(copy != map);
}

TEST(HashMap, TranslatorLookupWithoutConstructingKey) {
  HashMap<Name, int> map;
  map.Set(Name("alpha"), 1);
  map.Set(Name("beta"), 2);
  Name::constructions = 0;
  std::string_view query = "alpha";
  auto it = map.Find<StringViewTranslator>(query);
  ASSERT_TRUE(it != map.end());
  EXPECT_EQ(it->value, 1);
  EXPECT_FALSE(map.Contains<StringViewTranslator>(std::string_view("gamma")));
  EXPECT_EQ(Name::constructions, 0);  // 查找全程没有构造 Name

  // 插入：已存在时不构造，不存在时只构造一次。
  EXPECT_FALSE(map.Insert<StringViewTranslator>(std::string_view("beta"), 9).is_new_entry);
  EXPECT_EQ(Name::constructions, 0);
  auto r = map.Insert<StringViewTranslator>(std::string_view("gamma"), 3);
  EXPECT_TRUE(r.is_new_entry);
  EXPECT_EQ(Name::constructions, 1);
  EXPECT_EQ(map.at(Name("gamma")), 3);
}

TEST(HashSet, TranslatorAddAndCaseInsensitiveFind) {
  HashSet<Name> set;
  Name::constructions = 0;
  EXPECT_TRUE(set.AddWithTranslator<StringViewTranslator>(std::string_view("Content-Type"))
                  .is_new_entry);
  EXPECT_FALSE(set.AddWithTranslator<StringViewTranslator>(std::string_view("Content-Type"))
                   .is_new_entry);
  EXPECT_EQ(Name::constructions, 1);
  EXPECT_TRUE(set.Contains<StringViewTranslator>(std::string_view("Content-Type")));
  EXPECT_FALSE(set.Contains<StringViewTranslator>(std::string_view("content-type")));

  // 大小写不敏感的表：存入时就用折叠后的哈希，查找也用同一个 Translator。
  HashSet<Name> headers;
  struct Insert : ASCIICaseInsensitiveTranslator {
    static void Translate(Name& location, std::string_view s) {
      location = Name(std::string(s));
    }
  };
  headers.AddWithTranslator<Insert>(std::string_view("Content-Type"));
  EXPECT_TRUE(headers.Contains<ASCIICaseInsensitiveTranslator>(std::string_view("content-type")));
  EXPECT_TRUE(headers.Contains<ASCIICaseInsensitiveTranslator>(std::string_view("CONTENT-TYPE")));
  EXPECT_FALSE(headers.Contains<ASCIICaseInsensitiveTranslator>(std::string_view("accept")));
}

TEST(HashCountedSet, CountsAndRemoval) {
  HashCountedSet<int> set;
  EXPECT_TRUE(set.insert(7).is_new_entry);
  EXPECT_FALSE(set.insert(7).is_new_entry);
  set.insert(7, 3);
  set.insert(8);
  EXPECT_EQ(set.size(), 2u);  // 不同元素个数
  EXPECT_EQ(set.count(7), 5u);
  EXPECT_EQ(set.count(9), 0u);
  EXPECT_FALSE(set.erase(7));  // 5 → 4，仍存在
  EXPECT_EQ(set.count(7), 4u);
  EXPECT_TRUE(set.erase(8));  // 1 → 0，删除
  EXPECT_FALSE(set.Contains(8));
  EXPECT_FALSE(set.erase(8));
  set.RemoveAll(7);
  EXPECT_TRUE(set.empty());
}

TEST(HashCountedSet, ManyDuplicatesUseOneBucket) {
  HashCountedSet<int> set;
  for (int i = 0; i < 10000; ++i)
    set.insert(i % 10 + 1);
  EXPECT_EQ(set.size(), 10u);
  EXPECT_LE(set.Capacity(), 32u);
  unsigned total = 0;
  for (const auto& entry : set)
    total += entry.value;
  EXPECT_EQ(total, 10000u);
}
