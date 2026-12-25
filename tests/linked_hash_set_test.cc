#include <algorithm>
#include <list>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

#include "check_helper.h"
#include "mini_test.h"
#include "wtf/linked_hash_set.h"
#include "wtf/ref_counted.h"

namespace {

struct Node : RefCounted<Node> {
  static int live;
  Node() { ++live; }
  ~Node() { --live; }
};
int Node::live = 0;

template <typename Set>
std::vector<int> ToVector(const Set& set) {
  return std::vector<int>(set.begin(), set.end());
}

}  // namespace

TEST(VectorBackedLinkedList, LinkUnlinkAndFreeListReuse) {
  WTF::VectorBackedLinkedList<int> list;
  using L = WTF::VectorBackedLinkedList<int>;
  EXPECT_EQ(list.Head(), L::kAnchor);
  wtf_size_t a = list.InsertBefore(L::kAnchor, 1);  // [1]
  wtf_size_t b = list.InsertBefore(L::kAnchor, 2);  // [1 2]
  wtf_size_t c = list.InsertBefore(a, 0);           // [0 1 2]
  EXPECT_EQ(list.size(), 3u);
  EXPECT_EQ(list.Head(), c);
  EXPECT_EQ(list.Tail(), b);
  EXPECT_EQ(list.Next(c), a);
  EXPECT_EQ(list.Prev(a), c);

  list.MoveBefore(L::kAnchor, c);  // [1 2 0]
  EXPECT_EQ(list.Head(), a);
  EXPECT_EQ(list.Tail(), c);

  wtf_size_t nodes = list.NodeCountForTesting();
  list.Erase(b);                                // [1 0]
  wtf_size_t d = list.InsertBefore(a, 7);       // [7 1 0]，复用 b 的槽位
  EXPECT_EQ(d, b);
  EXPECT_EQ(list.NodeCountForTesting(), nodes);
  EXPECT_EQ(list.ValueAt(list.Head()), 7);
}

TEST(LinkedHashSet, KeepsInsertionOrder) {
  LinkedHashSet<int> set;
  for (int v : {5, 3, 9, 1, 7})
    EXPECT_TRUE(set.insert(v).is_new_entry);
  auto result = set.insert(3);  // 已存在：位置不变
  EXPECT_FALSE(result.is_new_entry);
  EXPECT_EQ(*result.stored_value, 3);
  EXPECT_EQ(ToVector(set), (std::vector<int>{5, 3, 9, 1, 7}));
  EXPECT_EQ(set.front(), 5);
  EXPECT_EQ(set.back(), 7);

  std::vector<int> reversed(set.rbegin(), set.rend());
  EXPECT_EQ(reversed, (std::vector<int>{7, 1, 9, 3, 5}));
}

TEST(LinkedHashSet, MoveAndInsertBefore) {
  LinkedHashSet<int> set{1, 2, 3, 4};
  set.AppendOrMoveToLast(2);   // 1 3 4 2
  set.PrependOrMoveToFirst(4); // 4 1 3 2
  set.PrependOrMoveToFirst(5); // 5 4 1 3 2
  set.AppendOrMoveToLast(6);   // 5 4 1 3 2 6
  EXPECT_EQ(ToVector(set), (std::vector<int>{5, 4, 1, 3, 2, 6}));

  set.InsertBefore(3, 8);              // 5 4 1 8 3 2 6
  set.InsertBefore(set.find(5), 9);    // 9 5 4 1 8 3 2 6
  set.InsertBefore(set.end(), 10);     // 末尾追加
  set.InsertBefore(1, 6);              // 已存在：不移动
  EXPECT_EQ(ToVector(set), (std::vector<int>{9, 5, 4, 1, 8, 3, 2, 6, 10}));
}

TEST(LinkedHashSet, EraseRemoveFirstPopBack) {
  LinkedHashSet<int> set{1, 2, 3, 4, 5};
  set.erase(3);
  set.erase(42);  // 不存在：无操作
  set.RemoveFirst();
  set.pop_back();
  EXPECT_EQ(ToVector(set), (std::vector<int>{2, 4}));
  EXPECT_FALSE(set.Contains(1));
  EXPECT_TRUE(set.find(1) == set.end());
  EXPECT_EQ(*set.find(4), 4);
  set.erase(set.find(2));
  EXPECT_EQ(ToVector(set), (std::vector<int>{4}));
  set.clear();
  EXPECT_TRUE(set.empty());
  EXPECT_TRUE(set.begin() == set.end());
}

TEST(LinkedHashSet, IteratorSurvivesInsertions) {
  LinkedHashSet<int> set{1};
  auto it = set.begin();
  for (int i = 2; i < 1000; ++i)
    set.insert(i);  // 多次扩容：HashMap rehash、节点 Vector 重新分配
  EXPECT_EQ(*it, 1);
  ++it;
  EXPECT_EQ(*it, 2);
}

TEST(LinkedHashSet, FreedNodesAreReused) {
  LinkedHashSet<int> set;
  for (int i = 1; i <= 100; ++i)
    set.insert(i);
  wtf_size_t nodes = set.NodeCountForTesting();
  for (int round = 0; round < 10; ++round) {
    for (int i = 1; i <= 50; ++i)
      set.erase(i + round * 1000);
    for (int i = 1; i <= 50; ++i)
      set.insert(i + (round + 1) * 1000);
  }
  EXPECT_EQ(set.size(), 100u);
  EXPECT_EQ(set.NodeCountForTesting(), nodes);
}

// 用 std::list + std::unordered_map 做参照模型，随机对拍。
TEST(LinkedHashSet, MatchesReferenceModelRandomized) {
  std::mt19937 rng(20240601);
  LinkedHashSet<int> set;
  std::list<int> order;
  std::unordered_map<int, std::list<int>::iterator> index;
  for (int step = 0; step < 20000; ++step) {
    int v = static_cast<int>(rng() % 200) + 1;
    switch (rng() % 4) {
      case 0:
        set.insert(v);
        if (!index.count(v))
          index[v] = order.insert(order.end(), v);
        break;
      case 1:
        set.AppendOrMoveToLast(v);
        if (index.count(v))
          order.erase(index[v]);
        index[v] = order.insert(order.end(), v);
        break;
      case 2:
        set.PrependOrMoveToFirst(v);
        if (index.count(v))
          order.erase(index[v]);
        index[v] = order.insert(order.begin(), v);
        break;
      case 3:
        set.erase(v);
        if (index.count(v)) {
          order.erase(index[v]);
          index.erase(v);
        }
        break;
    }
    if (step % 1000 == 0)
      ASSERT_EQ(ToVector(set), std::vector<int>(order.begin(), order.end()));
  }
  EXPECT_EQ(ToVector(set), std::vector<int>(order.begin(), order.end()));
}

TEST(LinkedHashSet, RefPtrValuesReleasedOnErase) {
  Node::live = 0;
  {
    LinkedHashSet<scoped_refptr<Node>> set;
    std::vector<Node*> raw;
    for (int i = 0; i < 20; ++i) {
      auto n = WTF::MakeRefCounted<Node>();
      raw.push_back(n.get());
      set.insert(std::move(n));
    }
    EXPECT_EQ(Node::live, 20);
    EXPECT_TRUE(set.Contains(raw[3]));  // 裸指针查找
    EXPECT_EQ(set.front().get(), raw[0]);
    set.erase(raw[3]);
    set.RemoveFirst();
    EXPECT_EQ(Node::live, 18);  // 节点进入空闲链表时值已被重置，立刻释放
  }
  EXPECT_EQ(Node::live, 0);
}

TEST(LinkedHashSet, CopyAndSwap) {
  LinkedHashSet<int> a{1, 2, 3};
  LinkedHashSet<int> b = a;  // 拷贝：下标在新对象中同样有效
  b.AppendOrMoveToLast(1);
  EXPECT_EQ(ToVector(a), (std::vector<int>{1, 2, 3}));
  EXPECT_EQ(ToVector(b), (std::vector<int>{2, 3, 1}));
  a.swap(b);
  EXPECT_EQ(ToVector(a), (std::vector<int>{2, 3, 1}));
  EXPECT_EQ(ToVector(b), (std::vector<int>{1, 2, 3}));
}

#if WTF_DCHECK_IS_ON
TEST(LinkedHashSet, DchecksOnEmptyAccess) {
  LinkedHashSet<int> set;
  EXPECT_CHECK_DEATH(set.front());
  EXPECT_CHECK_DEATH(set.RemoveFirst());
}
#endif
