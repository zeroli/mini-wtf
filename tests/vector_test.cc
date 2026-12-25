#include <memory>
#include <string>

#include "check_helper.h"
#include "mini_test.h"
#include "wtf/allocator/partition_alloc.h"
#include "wtf/allocator/partitions.h"
#include "wtf/ref_counted.h"
#include "wtf/vector.h"

namespace {

// 统计构造/析构次数的非平凡类型，用于发现泄漏与重复析构。
struct Counted {
  static int live;
  int value;
  Counted() : value(0) { ++live; }
  Counted(int v) : value(v) { ++live; }  // NOLINT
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

// 含有指向自身的指针：不可 memcpy 重定位，必须调用移动构造。
struct SelfRef {
  SelfRef* self;
  int value;
  SelfRef(int v = 0) : self(this), value(v) {}  // NOLINT
  SelfRef(const SelfRef& o) : self(this), value(o.value) {}
  SelfRef& operator=(const SelfRef& o) {
    value = o.value;
    return *this;
  }
};

}  // namespace

static_assert(sizeof(Vector<int>) == 16, "Vector header should be 16 bytes");
static_assert(VectorTraits<int>::kCanMoveWithMemcpy, "");
static_assert(VectorTraits<scoped_refptr<int>>::kCanMoveWithMemcpy, "");
static_assert(VectorTraits<std::unique_ptr<int>>::kCanInitializeWithMemset, "");
static_assert(!VectorTraits<Counted>::kCanMoveWithMemcpy, "");
static_assert(!VectorTraits<double>::kCanCompareWithMemcmp, "");

TEST(Vector, BasicPushAndIndex) {
  Vector<int> v;
  EXPECT_TRUE(v.empty());
  EXPECT_EQ(v.capacity(), 0u);
  for (int i = 0; i < 100; ++i)
    v.push_back(i);
  EXPECT_EQ(v.size(), 100u);
  for (wtf_size_t i = 0; i < v.size(); ++i)
    ASSERT_EQ(v[i], static_cast<int>(i));
  EXPECT_EQ(v.front(), 0);
  EXPECT_EQ(v.back(), 99);
  int sum = 0;
  for (int x : v)
    sum += x;
  EXPECT_EQ(sum, 4950);
}

TEST(Vector, BoundsCheckedAccess) {
  Vector<int> v = {1, 2, 3};
  EXPECT_CHECK_DEATH(v[3]);
  EXPECT_CHECK_DEATH(v.at(100));
  Vector<int> empty;
  EXPECT_CHECK_DEATH(empty.pop_back());
}

TEST(Vector, GrowthUsesAllocatorSlack) {
  Vector<char> v;
  v.push_back('a');
  // 首次扩容到 4 字节，但 Buffer 分区最小 slot 为 16 字节，容量直接用满 16。
  EXPECT_EQ(v.capacity(), 16u);
  Vector<int> w;
  w.reserve(100);  // 400 字节 → slot 448
  EXPECT_EQ(w.capacity(), 112u);
}

TEST(Vector, GrowthIsAtLeast25Percent) {
  Vector<int> v;
  wtf_size_t last_capacity = 0;
  int reallocations = 0;
  for (int i = 0; i < 100000; ++i) {
    v.push_back(i);
    if (v.capacity() != last_capacity) {
      if (last_capacity)
        ASSERT_GE(v.capacity(), last_capacity + last_capacity / 4);
      last_capacity = v.capacity();
      ++reallocations;
    }
  }
  EXPECT_LT(reallocations, 60);
}

TEST(Vector, InlineCapacityAvoidsHeap) {
  auto* buffer_partition = WTF::Partitions::BufferPartition();
  size_t before = buffer_partition->GetStats().allocation_count;
  {
    Vector<int, 8> v;
    for (int i = 0; i < 8; ++i)
      v.push_back(i);
    EXPECT_EQ(v.capacity(), 8u);
    EXPECT_EQ(buffer_partition->GetStats().allocation_count, before);  // 零堆分配
    v.push_back(8);  // 第 9 个元素溢出到堆
    EXPECT_EQ(buffer_partition->GetStats().allocation_count, before + 1);
    EXPECT_EQ(v[8], 8);
    v.Shrink(3);
    v.shrink_to_fit();  // 回到内联缓冲区
    EXPECT_EQ(v.capacity(), 8u);
    EXPECT_EQ(buffer_partition->GetStats().allocation_count, before);
    EXPECT_EQ(v[2], 2);
  }
  EXPECT_EQ(buffer_partition->GetStats().allocation_count, before);
}

TEST(Vector, NonTrivialTypesNoLeaks) {
  Counted::live = 0;
  {
    Vector<Counted> v;
    for (int i = 0; i < 50; ++i)
      v.push_back(Counted(i));
    EXPECT_EQ(Counted::live, 50);
    v.insert(0, Counted(-5));
    v.EraseAt(10, 5);
    EXPECT_EQ(Counted::live, 46);
    EXPECT_EQ(v[0].value, -5);
    EXPECT_EQ(v[10].value, 14);
    Vector<Counted> copy = v;
    EXPECT_EQ(Counted::live, 92);
    EXPECT_TRUE(copy == v);
    Vector<Counted> moved = std::move(copy);
    EXPECT_EQ(Counted::live, 92);
    EXPECT_TRUE(copy.empty());
    v.resize(10);
    EXPECT_EQ(Counted::live, 56);
    v.clear();
    EXPECT_EQ(Counted::live, 46);
  }
  EXPECT_EQ(Counted::live, 0);
}

TEST(Vector, NonRelocatableTypeUsesMoveCtor) {
  Vector<SelfRef> v;
  for (int i = 0; i < 100; ++i)
    v.push_back(SelfRef(i));
  v.insert(50, SelfRef(-1));
  v.EraseAt(10);
  for (wtf_size_t i = 0; i < v.size(); ++i)
    ASSERT_TRUE(v[i].self == &v[i]);
}

TEST(Vector, PushBackAliasingOwnElement) {
  Vector<std::string> v;
  v.push_back(std::string(100, 'x'));
  while (v.size() < v.capacity())
    v.push_back("pad");
  // 下一次 push_back 会扩容，而参数恰好引用旧缓冲区中的元素
  v.push_back(v[0]);
  EXPECT_EQ(v.back(), std::string(100, 'x'));
  v.insert(1, v.back());
  EXPECT_EQ(v[1], std::string(100, 'x'));
  v.AppendVector(v);
  EXPECT_EQ(v.back(), std::string(100, 'x'));
}

TEST(Vector, InsertEraseFindReverse) {
  Vector<int> v = {1, 2, 3, 4, 5};
  v.insert(0, 0);
  v.insert(v.size(), 6);
  v.push_front(-1);
  EXPECT_TRUE((v == Vector<int>{-1, 0, 1, 2, 3, 4, 5, 6}));
  v.EraseAt(1, 3);
  EXPECT_TRUE((v == Vector<int>{-1, 3, 4, 5, 6}));
  EXPECT_EQ(v.Find(5), 3u);
  EXPECT_EQ(v.Find(42), kNotFound);
  EXPECT_TRUE(v.Contains(6));
  v.push_back(3);
  EXPECT_EQ(v.ReverseFind(3), 5u);
  v.Reverse();
  EXPECT_EQ(v.front(), 3);
  EXPECT_CHECK_DEATH(v.insert(100, 1));
  EXPECT_CHECK_DEATH(v.EraseAt(2, 100));
}

TEST(Vector, ResizeZeroInitializesAndFill) {
  Vector<int> v;
  v.resize(10);
  for (int x : v)
    ASSERT_EQ(x, 0);
  v.Fill(7, 20);
  EXPECT_EQ(v.size(), 20u);
  EXPECT_EQ(v[19], 7);
  Vector<char> chars(5, 'z');
  EXPECT_EQ(chars[4], 'z');
}

TEST(Vector, SwapAndMoveWithInlineBuffers) {
  Vector<Counted, 4> a = {1, 2};
  Vector<Counted, 4> b = {3, 4, 5, 6, 7, 8};  // 在堆上
  a.swap(b);
  EXPECT_EQ(a.size(), 6u);
  EXPECT_EQ(b.size(), 2u);
  EXPECT_EQ(a[5].value, 8);
  EXPECT_EQ(b[1].value, 2);
  Vector<Counted, 4> c = std::move(b);  // 内联 → 逐个搬运
  EXPECT_EQ(c[0].value, 1);
  EXPECT_TRUE(b.empty());
  c = a;  // 拷贝赋值
  EXPECT_TRUE(c == a);

  Vector<int> x = {1};
  Vector<int> y;
  x.swap(y);
  EXPECT_TRUE(x.empty());
  EXPECT_EQ(y[0], 1);
}

TEST(Vector, RefPtrElementsRelocateWithMemcpy) {
  struct Obj : RefCounted<Obj> {};
  scoped_refptr<Obj> obj = WTF::MakeRefCounted<Obj>();
  {
    Vector<scoped_refptr<Obj>> v;
    for (int i = 0; i < 1000; ++i)
      v.push_back(obj);  // 多次扩容都只是 memcpy/realloc，计数不受影响
    EXPECT_FALSE(obj->HasOneRef());
    v.resize(2000);  // 新元素 memset 为 0 → 空指针
    EXPECT_TRUE(v[1999] == nullptr);
  }
  EXPECT_TRUE(obj->HasOneRef());
}

TEST(Vector, EmplaceBackAndUniquePtr) {
  Vector<std::unique_ptr<int>> v;
  for (int i = 0; i < 20; ++i)
    v.emplace_back(new int(i));
  EXPECT_EQ(*v[19], 19);
  Vector<std::pair<int, std::string>> pairs;
  pairs.emplace_back(1, "one");
  EXPECT_EQ(pairs[0].second, std::string("one"));
}
