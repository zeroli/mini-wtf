#include <cstdint>
#include <cstring>
#include <set>
#include <thread>
#include <vector>

#include "check_helper.h"
#include "mini_test.h"
#include "wtf/allocator/allocator.h"
#include "wtf/allocator/partition_alloc.h"
#include "wtf/allocator/partitions.h"

using WTF::PartitionRoot;
namespace pa = WTF::partition;

TEST(PartitionAlloc, BucketMappingIsTightAndMonotonic) {
  size_t prev_index = 0;
  for (size_t size = 1; size <= pa::kMaxBucketedSize; ++size) {
    size_t index = pa::SizeToBucketIndex(size);
    ASSERT_LT(index, pa::kNumBuckets);
    size_t slot = pa::BucketIndexToSlotSize(index);
    ASSERT_GE(slot, size);  // slot 能装下
    if (index > 0) {
      ASSERT_LT(pa::BucketIndexToSlotSize(index - 1), size);  // 且是最小的那个
    }
    ASSERT_GE(index, prev_index);
    prev_index = index;
    ASSERT_EQ(slot % pa::kAlignment, 0u);
  }
  EXPECT_EQ(pa::BucketIndexToSlotSize(pa::kNumBuckets - 1), pa::kMaxBucketedSize);
  EXPECT_EQ(PartitionRoot::ActualSize(129), 160u);
  EXPECT_EQ(PartitionRoot::ActualSize(1000), 1024u);
}

TEST(PartitionAlloc, BasicAllocFree) {
  PartitionRoot root("test");
  void* a = root.Alloc(24);
  void* b = root.Alloc(24);
  ASSERT_TRUE(a != nullptr);
  EXPECT_NE(a, b);
  EXPECT_EQ(reinterpret_cast<uintptr_t>(a) % pa::kAlignment, 0u);
  EXPECT_EQ(PartitionRoot::GetAllocatedSize(a), 32u);
  EXPECT_EQ(PartitionRoot::FromPointer(a), &root);
  // 同一 bucket 的连续分配在地址上相邻
  EXPECT_EQ(static_cast<char*>(b) - static_cast<char*>(a), 32);
  std::memset(a, 0xAB, 24);
  std::memset(b, 0xCD, 24);
  EXPECT_EQ(static_cast<unsigned char*>(a)[23], 0xAB);

  auto stats = root.GetStats();
  EXPECT_EQ(stats.allocation_count, 2u);
  EXPECT_EQ(stats.allocated_bytes, 64u);
  EXPECT_EQ(stats.super_page_count, 1u);

  PartitionRoot::Free(a);
  // LIFO：刚释放的 slot 立刻被复用（对缓存友好）
  void* c = root.Alloc(20);
  EXPECT_EQ(c, a);
  PartitionRoot::Free(b);
  PartitionRoot::Free(c);
  EXPECT_EQ(root.GetStats().allocation_count, 0u);
  EXPECT_EQ(root.GetStats().allocated_bytes, 0u);
}

TEST(PartitionAlloc, DifferentBucketsDoNotShareSpans) {
  PartitionRoot root("test");
  void* small = root.Alloc(16);
  void* big = root.Alloc(1000);
  size_t page_small = reinterpret_cast<uintptr_t>(small) >> pa::kPartitionPageShift;
  size_t page_big = reinterpret_cast<uintptr_t>(big) >> pa::kPartitionPageShift;
  EXPECT_NE(page_small, page_big);
  PartitionRoot::Free(small);
  PartitionRoot::Free(big);
}

TEST(PartitionAlloc, ManyAllocationsAcrossSpansAndSuperPages) {
  PartitionRoot root("test");
  std::vector<void*> ptrs;
  std::set<void*> unique;
  // 4 MiB 的 64 字节对象，至少需要 3 个超级页
  for (int i = 0; i < 65536; ++i) {
    void* p = root.Alloc(64);
    *static_cast<int*>(p) = i;
    ptrs.push_back(p);
    unique.insert(p);
  }
  EXPECT_EQ(unique.size(), ptrs.size());
  EXPECT_GE(root.GetStats().super_page_count, 3u);
  for (int i = 0; i < 65536; ++i)
    ASSERT_EQ(*static_cast<int*>(ptrs[i]), i);
  for (void* p : ptrs)
    PartitionRoot::Free(p);
  EXPECT_EQ(root.GetStats().allocation_count, 0u);
  // 释放后再分配不应申请新的超级页
  size_t super_pages = root.GetStats().super_page_count;
  for (int i = 0; i < 65536; ++i)
    ptrs[i] = root.Alloc(64);
  EXPECT_EQ(root.GetStats().super_page_count, super_pages);
  for (void* p : ptrs)
    PartitionRoot::Free(p);
}

TEST(PartitionAlloc, DirectMap) {
  PartitionRoot root("test");
  size_t committed_before = root.GetStats().committed_bytes;
  size_t size = 300 * 1024;
  char* p = static_cast<char*>(root.Alloc(size));
  ASSERT_TRUE(p != nullptr);
  EXPECT_EQ(root.GetStats().direct_map_count, 1u);
  EXPECT_GE(PartitionRoot::GetAllocatedSize(p), size);
  EXPECT_EQ(PartitionRoot::GetAllocatedSize(p), PartitionRoot::ActualSize(size));
  p[0] = 1;
  p[size - 1] = 2;  // 整块可写
  PartitionRoot::Free(p);
  EXPECT_EQ(root.GetStats().direct_map_count, 0u);
  EXPECT_EQ(root.GetStats().committed_bytes, committed_before);
}

TEST(PartitionAlloc, ReallocInPlaceAndMove) {
  PartitionRoot root("test");
  char* p = static_cast<char*>(root.Alloc(100));  // slot 112
  std::memcpy(p, "hello", 6);
  char* same = static_cast<char*>(root.Realloc(p, 110));
  EXPECT_EQ(same, p);  // 同一个 slot，原地返回
  char* moved = static_cast<char*>(root.Realloc(same, 5000));
  EXPECT_NE(moved, p);
  EXPECT_EQ(std::strcmp(moved, "hello"), 0);
  char* huge = static_cast<char*>(root.Realloc(moved, 200 * 1024));
  EXPECT_EQ(std::strcmp(huge, "hello"), 0);
  PartitionRoot::Free(huge);
  EXPECT_EQ(root.GetStats().allocation_count, 0u);
}

TEST(PartitionAlloc, AllocZeroed) {
  PartitionRoot root("test");
  char* p = static_cast<char*>(root.Alloc(48));
  std::memset(p, 0xFF, 48);
  PartitionRoot::Free(p);
  char* z = static_cast<char*>(root.AllocZeroed(48));
  EXPECT_EQ(z, p);
  for (int i = 0; i < 48; ++i)
    ASSERT_EQ(z[i], 0);
  PartitionRoot::Free(z);
}

TEST(PartitionAlloc, DetectsDoubleFree) {
  PartitionRoot root("test");
  void* p = root.Alloc(32);
  PartitionRoot::Free(p);
  EXPECT_CHECK_DEATH(PartitionRoot::Free(p));
}

TEST(PartitionAlloc, DetectsFreelistCorruption) {
  PartitionRoot root("test");
  void* a = root.Alloc(32);
  void* b = root.Alloc(32);
  PartitionRoot::Free(a);
  // 模拟 UAF 写：覆写已释放 slot 中的空闲链表指针
  static_cast<uintptr_t*>(a)[0] = 0x4141414141414141ull;
  EXPECT_CHECK_DEATH(root.Alloc(32));
  (void)b;
}

TEST(PartitionAlloc, DetectsInteriorPointerFree) {
  PartitionRoot root("test");
  char* p = static_cast<char*>(root.Alloc(64));
  EXPECT_CHECK_DEATH(PartitionRoot::Free(p + 16));
  PartitionRoot::Free(p);
}

TEST(PartitionAlloc, ThreadSafety) {
  PartitionRoot root("test");
  constexpr int kThreads = 4;
  std::vector<std::thread> threads;
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&root, t] {
      std::vector<void*> mine;
      for (int i = 0; i < 20000; ++i) {
        size_t size = 16 + (i * 37 + t) % 2000;
        void* p = root.Alloc(size);
        std::memset(p, t, size);
        mine.push_back(p);
        if (i % 3 == 0) {
          PartitionRoot::Free(mine.back());
          mine.pop_back();
        }
      }
      for (void* p : mine)
        PartitionRoot::Free(p);
    });
  }
  for (auto& th : threads)
    th.join();
  EXPECT_EQ(root.GetStats().allocation_count, 0u);
}

namespace {
class FastObject {
  USING_FAST_MALLOC(FastObject);

 public:
  int value = 7;
};

struct EmbeddedOnly {
  DISALLOW_NEW();

 public:
  int x = 0;
};
}  // namespace

TEST(Partitions, UsingFastMallocAndPartitionIsolation) {
  FastObject* obj = new FastObject;
  EXPECT_EQ(obj->value, 7);
  EXPECT_EQ(PartitionRoot::FromPointer(obj),
            WTF::Partitions::FastMallocPartition());
  delete obj;

  void* buffer = WTF::Partitions::BufferMalloc(100);
  EXPECT_EQ(PartitionRoot::FromPointer(buffer), WTF::Partitions::BufferPartition());
  // 不同分区的内存位于不同超级页
  FastObject* obj2 = new FastObject;
  EXPECT_NE(reinterpret_cast<uintptr_t>(buffer) & pa::kSuperPageBaseMask,
            reinterpret_cast<uintptr_t>(obj2) & pa::kSuperPageBaseMask);
  delete obj2;
  WTF::Partitions::BufferFree(buffer);
  EXPECT_EQ(WTF::Partitions::BufferPotentialCapacity(100), 112u);

  EmbeddedOnly on_stack;  // 只能嵌入，不能 new
  EXPECT_EQ(on_stack.x, 0);
}
