#include <algorithm>
#include <deque>
#include <random>
#include <string>

#include "check_helper.h"
#include "mini_test.h"
#include "wtf/deque.h"
#include "wtf/ref_counted.h"

namespace {

struct Counted {
  static int live;
  int value;
  Counted(int v = 0) : value(v) { ++live; }  // NOLINT
  Counted(const Counted& o) : value(o.value) { ++live; }
  Counted(Counted&& o) noexcept : value(o.value) {
    o.value = -1;
    ++live;
  }
  Counted& operator=(const Counted&) = default;
  ~Counted() { --live; }
  bool operator==(const Counted& o) const { return value == o.value; }
};
int Counted::live = 0;

// å«è‡ªæŒ‡æŒ‡é’ˆï¼ŒéªŒè¯æ‰©å®¹/æ‹‰ç›´æ—¶èµ°çš„æ˜¯ç§»åŠ¨æž„é€ è€Œä¸æ˜¯ memcpyã€‚
struct SelfRef {
  SelfRef* self;
  int value;
  SelfRef(int v = 0) : self(this), value(v) {}  // NOLINT
  SelfRef(const SelfRef& o) : self(this), value(o.value) {}
  bool Valid() const { return self == this; }
};

}  // namespace

static_assert(sizeof(Deque<int>) == 24, "Deque = æŒ‡é’ˆ + capacity + size + startï¼ˆå«å¯¹é½ï¼‰");

TEST(Deque, PushPopBothEnds) {
  Deque<int> d;
  EXPECT_TRUE(d.empty());
  d.push_back(2);
  d.push_back(3);
  d.push_front(1);
  d.push_front(0);
  ASSERT_EQ(d.size(), 4u);
  for (int i = 0; i < 4; ++i)
    EXPECT_EQ(d[i], i);
  EXPECT_EQ(d.front(), 0);
  EXPECT_EQ(d.back(), 3);
  EXPECT_EQ(d.TakeFirst(), 0);
  EXPECT_EQ(d.TakeLast(), 3);
  EXPECT_EQ(d.size(), 2u);
  d.pop_front();
  d.pop_back();
  EXPECT_TRUE(d.empty());
}

TEST(Deque, WrapAroundWithoutGrowing) {
  Deque<int> d;
  d.push_back(0);
  wtf_size_t cap = d.capacity();
  EXPECT_GE(cap, Deque<int>::kMinimumCapacity);
  // å½“ä½œ FIFO é˜Ÿåˆ—åå¤è¿›å‡ºï¼šstart_ ä¼šç»•åœˆï¼Œä½†å®¹é‡å§‹ç»ˆä¸å˜ã€‚
  int next_in = 1, next_out = 0;
  for (int round = 0; round < 1000; ++round) {
    d.push_back(next_in++);
    d.push_back(next_in++);
    EXPECT_EQ(d.TakeFirst(), next_out++);
    EXPECT_EQ(d.TakeFirst(), next_out++);
  }
  EXPECT_EQ(d.capacity(), cap);
  EXPECT_EQ(d.size(), 1u);
}

TEST(Deque, GrowWhileWrappedLinearizes) {
  Deque<int> d;
  for (int i = 0; i < 10; ++i)
    d.push_back(i);
  // push_front è®© start_ ç»•åˆ°ç¼“å†²åŒºå°¾éƒ¨ï¼Œå…ƒç´ åˆ†æˆä¸¤æ®µã€‚
  for (int i = 1; i <= 6; ++i)
    d.push_front(-i);
  wtf_size_t cap = d.capacity();
  EXPECT_NE(d.StartIndexForTesting(), 0u);
  while (d.size() < cap)
    d.push_back(static_cast<int>(d.size()) - 6);
  d.push_back(12345);  // è§¦å‘æ‰©å®¹
  EXPECT_GT(d.capacity(), cap);
  EXPECT_EQ(d.StartIndexForTesting(), 0u);  // æ‰©å®¹åŽè¢«"æ‹‰ç›´"
  for (wtf_size_t i = 0; i < d.size() - 1; ++i)
    ASSERT_EQ(d[i], static_cast<int>(i) - 6);
  EXPECT_EQ(d.back(), 12345);
}

TEST(Deque, MatchesStdDequeRandomized) {
  std::mt19937 rng(42);
  Deque<std::string> d;
  std::deque<std::string> ref;
  for (int step = 0; step < 20000; ++step) {
    int op = rng() % 5;
    std::string s = std::to_string(step);
    if (op == 0) {
      d.push_back(s);
      ref.push_back(s);
    } else if (op == 1) {
      d.push_front(s);
      ref.push_front(s);
    } else if (op == 2 && !ref.empty()) {
      ASSERT_EQ(d.TakeFirst(), ref.front());
      ref.pop_front();
    } else if (op == 3 && !ref.empty()) {
      ASSERT_EQ(d.TakeLast(), ref.back());
      ref.pop_back();
    } else if (!ref.empty()) {
      wtf_size_t i = rng() % ref.size();
      ASSERT_EQ(d[i], ref[i]);
    }
    ASSERT_EQ(d.size(), ref.size());
  }
  wtf_size_t i = 0;
  for (const std::string& s : d)
    ASSERT_EQ(s, ref[i++]);
}

TEST(Deque, NonTrivialNoLeak) {
  Counted::live = 0;
  {
    Deque<Counted> d;
    for (int i = 0; i < 50; ++i) {
      d.push_back(Counted(i));
      d.push_front(Counted(-i));
    }
    EXPECT_EQ(Counted::live, 100);
    for (int i = 0; i < 30; ++i)
      d.pop_front();
    EXPECT_EQ(Counted::live, 70);
    Deque<Counted> copy = d;
    EXPECT_EQ(Counted::live, 140);
    EXPECT_TRUE(copy == d);
    copy.clear();
    EXPECT_EQ(Counted::live, 70);
  }
  EXPECT_EQ(Counted::live, 0);
}

TEST(Deque, NonRelocatableElements) {
  Deque<SelfRef> d;
  for (int i = 0; i < 40; ++i) {
    d.push_front(SelfRef(i));
    d.push_back(SelfRef(i));
  }
  for (const SelfRef& s : d)
    ASSERT_TRUE(s.Valid());
}

TEST(Deque, InlineCapacity) {
  Deque<int, 4> d;
  EXPECT_EQ(d.capacity(), 4u);
  d.push_back(1);
  d.push_front(0);
  d.push_back(2);
  d.push_front(-1);
  EXPECT_EQ(d.capacity(), 4u);  // ä»åœ¨å†…è”ç¼“å†²åŒº
  Deque<int, 4> moved = std::move(d);
  EXPECT_TRUE(d.empty());
  ASSERT_EQ(moved.size(), 4u);
  for (int i = 0; i < 4; ++i)
    EXPECT_EQ(moved[i], i - 1);
  moved.push_back(3);  // æº¢å‡ºåˆ°å †
  EXPECT_GE(moved.capacity(), (Deque<int, 4>::kMinimumCapacity));
  for (int i = 0; i < 5; ++i)
    EXPECT_EQ(moved[i], i - 1);
}

TEST(Deque, MoveStealsHeapBuffer) {
  Deque<int> a;
  for (int i = 0; i < 100; ++i)
    a.push_back(i);
  const int* storage = &a.front();
  Deque<int> b = std::move(a);
  EXPECT_TRUE(a.empty());
  EXPECT_EQ(&b.front(), storage);  // æŒ‡é’ˆè¢«ç›´æŽ¥å·èµ°ï¼Œæ²¡æœ‰é€ä¸ªæ¬
}

TEST(Deque, SwapInlineAndHeap) {
  Deque<Counted, 2> small;
  small.push_back(Counted(1));
  Deque<Counted, 2> big;
  for (int i = 0; i < 10; ++i)
    big.push_back(Counted(i * 10));
  small.swap(big);
  EXPECT_EQ(small.size(), 10u);
  EXPECT_EQ(big.size(), 1u);
  EXPECT_EQ(big.front().value, 1);
  EXPECT_EQ(small.back().value, 90);
}

TEST(Deque, AliasingPushWhenFull) {
  Deque<std::string> d;
  d.push_back(std::string(50, 'x'));
  while (d.size() < d.capacity())
    d.push_back("y");
  d.push_back(d.front());  // å¼•ç”¨è‡ªèº«å…ƒç´ ä¸”è§¦å‘æ‰©å®¹
  d.push_front(d.back());
  EXPECT_EQ(d.back(), std::string(50, 'x'));
  EXPECT_EQ(d.front(), std::string(50, 'x'));
}

TEST(Deque, IteratorsAndFind) {
  Deque<int> d;
  for (int i = 0; i < 5; ++i)
    d.push_front(i);  // 4 3 2 1 0
  EXPECT_EQ(d.end() - d.begin(), 5);
  EXPECT_EQ(*(d.begin() + 2), 2);
  int expect = 0;
  for (auto it = d.rbegin(); it != d.rend(); ++it)
    EXPECT_EQ(*it, expect++);
  EXPECT_TRUE(d.Contains(3));
  EXPECT_FALSE(d.Contains(7));
  EXPECT_EQ(d.find(1) - d.begin(), 3);
  std::sort(d.begin(), d.end());  // éšæœºè®¿é—®è¿­ä»£å™¨å¯ç”¨äºŽæ ‡å‡†ç®—æ³•
  for (int i = 0; i < 5; ++i)
    EXPECT_EQ(d[i], i);
}

TEST(Deque, RefPtrElements) {
  struct Node : RefCounted<Node> {};
  scoped_refptr<Node> n = WTF::MakeRefCounted<Node>();
  {
    Deque<scoped_refptr<Node>> d;
    for (int i = 0; i < 40; ++i)
      d.push_front(n);
    EXPECT_FALSE(n->HasOneRef());
  }
  EXPECT_TRUE(n->HasOneRef());
}

TEST(Deque, BoundsAndEmptyChecks) {
  Deque<int> d;
  EXPECT_CHECK_DEATH(d.pop_front());
  EXPECT_CHECK_DEATH(d.pop_back());
  d.push_back(1);
  EXPECT_CHECK_DEATH(d[1]);
}

