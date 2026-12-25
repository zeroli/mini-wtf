// PartitionAlloc-lite：Chromium PartitionAlloc 的教学精简版。
//
// ┌──────────────────────── 超级页 super page（2 MiB，按 2 MiB 对齐）────────────────────────┐
// │ 分区页 0（16 KiB）：元数据  │ 分区页 1 │ 分区页 2 │ ...                         │ 分区页 127 │
// │ SuperPageHeader            │◄── slot span（属于某个 bucket，切成等大的 slot）──►│            │
// │ SlotSpanMetadata[128]      │ slot│slot│slot│...                                │            │
// └────────────────────────────────────────────────────────────────────────────────────────────┘
//
// 关键设计：
//  1. **地址即元数据索引**：任意对象指针 p，p & ~(2MiB-1) 就是超级页起点，
//     (p - 起点) >> 14 就是所在分区页编号，直接索引到 SlotSpanMetadata。
//     因此 Free(p) 无需对象头，O(1) 找到元数据。
//  2. **按大小分桶（bucket）**：同一 slot span 内所有 slot 大小相同，
//     不同大小的对象永远不会共享内存 → 降低 UAF 类型混淆的可利用性。
//  3. **空闲链表（freelist）**：空闲 slot 内部存放"下一个空闲 slot"的指针，
//     指针经过编码（字节翻转）并带有影子校验值，可检测内存破坏与 double free。
//  4. **惰性供给（lazy provisioning）**：新 slot span 不会一次性切好全部 slot，
//     而是每次只把约一个系统页的 slot 串进空闲链表，减少物理内存的触碰。
//  5. **直接映射（direct map）**：超过 kMaxBucketedSize 的大对象单独向 OS 申请。
//  6. **分区（partition）**：不同用途的对象使用不同的 PartitionRoot（见 partitions.h）。
//
// 与真实 PartitionAlloc 的主要差异（为便于学习而省略）：
//  - 没有保护页（guard page）、没有线程缓存（ThreadCache）、
//  - 空 slot span 不会 decommit 归还物理内存、
//  - 桶的划分更粗（每个 2 的幂区间 4 个桶）。
#ifndef WTF_ALLOCATOR_PARTITION_ALLOC_H_
#define WTF_ALLOCATOR_PARTITION_ALLOC_H_

#include <cstddef>
#include <cstdint>

#include "wtf/build_config.h"
#include "wtf/threading_primitives.h"

namespace WTF {

class PartitionRoot;

namespace partition {

constexpr size_t kSuperPageShift = 21;
constexpr size_t kSuperPageSize = size_t{1} << kSuperPageShift;  // 2 MiB
constexpr uintptr_t kSuperPageBaseMask = ~(uintptr_t{kSuperPageSize} - 1);
constexpr size_t kPartitionPageShift = 14;
constexpr size_t kPartitionPageSize = size_t{1} << kPartitionPageShift;  // 16 KiB
constexpr size_t kNumPartitionPagesPerSuperPage =
    kSuperPageSize / kPartitionPageSize;  // 128
constexpr size_t kSystemPageSize = 4096;
constexpr size_t kMaxPartitionPagesPerSlotSpan = 16;

constexpr size_t kAlignment = 16;  // 所有分配都按 16 字节对齐
constexpr size_t kSmallestSlotSize = 16;
constexpr size_t kMaxBucketedSize = size_t{1} << 16;  // 64 KiB
// 桶划分：16..128 每 16 字节一个（8 个）；之后每个 2 的幂区间 4 个桶。
constexpr size_t kNumSmallBuckets = 8;
constexpr size_t kBucketsPerOrder = 4;
constexpr size_t kFirstOrder = 7;  // 128 = 2^7
constexpr size_t kLastOrder = 15;  // 区间 (2^15, 2^16]
constexpr size_t kNumBuckets =
    kNumSmallBuckets + (kLastOrder - kFirstOrder + 1) * kBucketsPerOrder;  // 44

// 把请求大小映射为桶号（size <= kMaxBucketedSize）。
constexpr size_t SizeToBucketIndex(size_t size) {
  if (size <= kSmallestSlotSize)
    return 0;
  if (size <= 128)
    return (size + 15) / 16 - 1;
  // order: 满足 2^order < size <= 2^(order+1)
  size_t order = 63 - __builtin_clzll(static_cast<unsigned long long>(size - 1));
  size_t step = size_t{1} << (order - 2);
  size_t k = (size - (size_t{1} << order) + step - 1) / step;  // 1..4
  return kNumSmallBuckets + (order - kFirstOrder) * kBucketsPerOrder + (k - 1);
}

// 桶号对应的 slot 大小。
constexpr size_t BucketIndexToSlotSize(size_t index) {
  if (index < kNumSmallBuckets)
    return (index + 1) * 16;
  size_t rel = index - kNumSmallBuckets;
  size_t order = kFirstOrder + rel / kBucketsPerOrder;
  size_t k = rel % kBucketsPerOrder + 1;
  return (size_t{1} << order) + k * (size_t{1} << (order - 2));
}

struct PartitionBucket;

// 空闲 slot 的内部布局。next 指针被编码存储，shadow 是其按位取反，用于校验。
struct FreelistEntry {
  uintptr_t encoded_next;
  uintptr_t shadow;
};

// 每个分区页一份元数据；一个 slot span 占多个分区页时，只有首页的元数据有效，
// 其余页的 page_offset 记录到首页的距离。
struct SlotSpanMetadata {
  FreelistEntry* freelist_head;
  SlotSpanMetadata* next_span;  // 桶的活跃链表
  PartitionBucket* bucket;
  uint32_t num_allocated_slots;
  uint32_t num_unprovisioned_slots;
  uint16_t page_offset;
  bool in_active_list;
};

struct PartitionBucket {
  SlotSpanMetadata* active_head;  // 可能还有空闲 slot 的 span 链表
  uint32_t slot_size;
  uint16_t num_partition_pages;  // 每个 slot span 占几个分区页
  uint32_t slots_per_span;
};

// 超级页 / 直接映射区域的头部，位于区域起始处。
struct SuperPageHeader {
  PartitionRoot* root;
  bool is_direct_map;
  size_t direct_map_slot_size;   // 直接映射时对象可用大小
  size_t reservation_size;       // 整个区域大小
  SlotSpanMetadata spans[kNumPartitionPagesPerSuperPage];
};
static_assert(sizeof(SuperPageHeader) <= kPartitionPageSize,
              "metadata must fit in the first partition page");

}  // namespace partition

// 一个独立的分区（堆）。线程安全（内部持有自旋锁）。
class PartitionRoot {
 public:
  struct Stats {
    size_t committed_bytes = 0;     // 向 OS 申请的总字节数
    size_t allocated_bytes = 0;     // 当前已分配 slot 的总字节数
    size_t allocation_count = 0;    // 当前存活的分配数
    size_t super_page_count = 0;
    size_t direct_map_count = 0;
  };

  explicit PartitionRoot(const char* name);
  PartitionRoot(const PartitionRoot&) = delete;
  PartitionRoot& operator=(const PartitionRoot&) = delete;
  // 分区通常永不销毁；析构时归还所有超级页（仅测试使用）。
  ~PartitionRoot();

  void* Alloc(size_t size);
  void* AllocZeroed(size_t size);
  void* Realloc(void* ptr, size_t new_size);
  // 释放任意 PartitionRoot 分配的内存：所属分区由超级页头部记录。
  static void Free(void* ptr);

  // 分配 size 字节时实际得到的可用大小（即 slot 大小）。
  // Vector 用它把扩容后的"零头"也利用起来。
  static size_t ActualSize(size_t size);
  // ptr 实际可用的字节数。
  static size_t GetAllocatedSize(const void* ptr);
  // ptr 是否属于某个 PartitionRoot（仅检查超级页头部，用于测试/断言）。
  static PartitionRoot* FromPointer(const void* ptr);

  Stats GetStats();
  const char* name() const { return name_; }

 private:
  void* AllocSlowPath(partition::PartitionBucket* bucket);
  partition::SlotSpanMetadata* AllocNewSlotSpan(partition::PartitionBucket* bucket);
  void ProvisionMoreSlots(partition::SlotSpanMetadata* span);
  void* DirectMap(size_t size);
  void FreeInternal(void* ptr, partition::SuperPageHeader* header);

  const char* name_;
  SpinLock lock_;
  partition::PartitionBucket buckets_[partition::kNumBuckets];
  // 当前超级页中尚未使用的分区页范围 [next_page_, pages_end_)。
  char* next_page_ = nullptr;
  char* pages_end_ = nullptr;
  // 所有超级页（单链表，借用 header 之后的空间不合适，因此单独记录）。
  static constexpr size_t kMaxSuperPages = 1024;
  char* super_pages_[kMaxSuperPages];
  size_t num_super_pages_ = 0;
  Stats stats_;
};

}  // namespace WTF

#endif  // WTF_ALLOCATOR_PARTITION_ALLOC_H_
