#include "wtf/allocator/partition_alloc.h"

#include <cstring>

#include "wtf/allocator/page_allocator.h"
#include "wtf/assertions.h"
#include "wtf/checked_numeric.h"
#include "wtf/math_extras.h"

namespace WTF {

using namespace partition;

static_assert(sizeof(uintptr_t) == 8, "mini PartitionAlloc assumes 64-bit");

namespace {

// ---- 空闲链表指针编码 ----
// 把指针字节翻转存储：小端机器上，翻转后的值几乎不可能是合法的用户态地址。
// 若攻击者利用 UAF 读到空闲 slot 的内容，得到的不是可直接使用的堆地址；
// 若攻击者覆写了空闲链表，解码得到的也多半是非法地址，会立刻崩溃而不是被利用。
ALWAYS_INLINE uintptr_t EncodeFreelistPtr(FreelistEntry* ptr) {
  return __builtin_bswap64(reinterpret_cast<uintptr_t>(ptr));
}
ALWAYS_INLINE FreelistEntry* DecodeFreelistPtr(uintptr_t encoded) {
  return reinterpret_cast<FreelistEntry*>(__builtin_bswap64(encoded));
}

ALWAYS_INLINE SuperPageHeader* HeaderFromPtr(const void* ptr) {
  return reinterpret_cast<SuperPageHeader*>(reinterpret_cast<uintptr_t>(ptr) &
                                            kSuperPageBaseMask);
}

ALWAYS_INLINE SlotSpanMetadata* SpanFromPtr(SuperPageHeader* header,
                                            const void* ptr) {
  size_t page_index = (reinterpret_cast<uintptr_t>(ptr) -
                       reinterpret_cast<uintptr_t>(header)) >>
                      kPartitionPageShift;
  // 第 0 页是元数据，不可能存放对象。
  CHECK(page_index > 0 && page_index < kNumPartitionPagesPerSuperPage);
  SlotSpanMetadata* span = &header->spans[page_index];
  return span - span->page_offset;
}

ALWAYS_INLINE char* SpanStart(SlotSpanMetadata* span) {
  SuperPageHeader* header = HeaderFromPtr(span);
  size_t index = static_cast<size_t>(span - header->spans);
  return reinterpret_cast<char*>(header) + (index << kPartitionPageShift);
}

ALWAYS_INLINE void PushFreelist(SlotSpanMetadata* span, FreelistEntry* entry) {
  entry->encoded_next = EncodeFreelistPtr(span->freelist_head);
  entry->shadow = ~entry->encoded_next;
  span->freelist_head = entry;
}

ALWAYS_INLINE void* PopFreelist(SlotSpanMetadata* span) {
  FreelistEntry* entry = span->freelist_head;
  // 影子值校验：空闲 slot 被非法写入（UAF 写、越界写）时，这里大概率失败。
  CHECK(entry->shadow == ~entry->encoded_next);
  FreelistEntry* next = DecodeFreelistPtr(entry->encoded_next);
  // 下一项必须位于同一超级页内，否则说明链表被篡改。
  CHECK(!next || HeaderFromPtr(next) == HeaderFromPtr(entry));
  span->freelist_head = next;
  ++span->num_allocated_slots;
  // 清掉链表信息，避免把（编码后的）指针泄漏给调用者。
  entry->encoded_next = 0;
  entry->shadow = 0;
  return entry;
}

// 为给定 slot 大小选择 slot span 占用的分区页数：在 [最少页数, 16] 中选浪费比例最小的。
uint16_t ChoosePartitionPages(size_t slot_size) {
  size_t min_pages = (slot_size + kPartitionPageSize - 1) / kPartitionPageSize;
  size_t best_pages = min_pages;
  double best_waste = 1.0;
  for (size_t pages = min_pages; pages <= kMaxPartitionPagesPerSlotSpan;
       ++pages) {
    size_t span_bytes = pages * kPartitionPageSize;
    double waste = double(span_bytes % slot_size) / double(span_bytes);
    if (waste < best_waste - 1e-9) {
      best_waste = waste;
      best_pages = pages;
    }
    if (waste == 0)
      break;
  }
  return static_cast<uint16_t>(best_pages);
}

}  // namespace

PartitionRoot::PartitionRoot(const char* name) : name_(name) {
  for (size_t i = 0; i < kNumBuckets; ++i) {
    PartitionBucket& bucket = buckets_[i];
    bucket.active_head = nullptr;
    bucket.slot_size = static_cast<uint32_t>(BucketIndexToSlotSize(i));
    bucket.num_partition_pages = ChoosePartitionPages(bucket.slot_size);
    bucket.slots_per_span = static_cast<uint32_t>(
        bucket.num_partition_pages * kPartitionPageSize / bucket.slot_size);
  }
}

PartitionRoot::~PartitionRoot() {
  for (size_t i = 0; i < num_super_pages_; ++i)
    FreePages(super_pages_[i], kSuperPageSize);
}

void* PartitionRoot::Alloc(size_t size) {
  if (UNLIKELY(size > kMaxBucketedSize))
    return DirectMap(size);
  SpinLockGuard guard(lock_);
  PartitionBucket* bucket = &buckets_[SizeToBucketIndex(size)];
  SlotSpanMetadata* span = bucket->active_head;
  void* result;
  // 快路径：活跃链表头的 span 有空闲 slot，直接弹出。
  if (LIKELY(span && span->freelist_head))
    result = PopFreelist(span);
  else
    result = AllocSlowPath(bucket);
  stats_.allocated_bytes += bucket->slot_size;
  ++stats_.allocation_count;
  return result;
}

void* PartitionRoot::AllocZeroed(size_t size) {
  void* p = Alloc(size);
  std::memset(p, 0, GetAllocatedSize(p));
  return p;
}

NOINLINE void* PartitionRoot::AllocSlowPath(PartitionBucket* bucket) {
  // 1. 沿活跃链表寻找有空闲或未供给 slot 的 span，途中把已满的 span 摘掉。
  SlotSpanMetadata* span = bucket->active_head;
  while (span) {
    if (span->freelist_head)
      return PopFreelist(span);
    if (span->num_unprovisioned_slots) {
      ProvisionMoreSlots(span);
      return PopFreelist(span);
    }
    SlotSpanMetadata* next = span->next_span;
    span->next_span = nullptr;
    span->in_active_list = false;  // 已满；有 slot 被释放时再回到链表
    bucket->active_head = next;
    span = next;
  }
  // 2. 没有可用的 span，切一个新的。
  span = AllocNewSlotSpan(bucket);
  span->next_span = nullptr;
  span->in_active_list = true;
  bucket->active_head = span;
  ProvisionMoreSlots(span);
  return PopFreelist(span);
}

SlotSpanMetadata* PartitionRoot::AllocNewSlotSpan(PartitionBucket* bucket) {
  size_t bytes = size_t{bucket->num_partition_pages} * kPartitionPageSize;
  if (static_cast<size_t>(pages_end_ - next_page_) < bytes) {
    // 当前超级页剩余空间不足：申请新超级页（剩余的零头直接放弃，与 PA 一致）。
    CHECK(num_super_pages_ < kMaxSuperPages);
    char* super_page =
        static_cast<char*>(AllocPages(kSuperPageSize, kSuperPageSize));
    CHECK(super_page);
    auto* header = reinterpret_cast<SuperPageHeader*>(super_page);
    header->root = this;
    header->is_direct_map = false;
    header->reservation_size = kSuperPageSize;
    super_pages_[num_super_pages_++] = super_page;
    stats_.committed_bytes += kSuperPageSize;
    ++stats_.super_page_count;
    next_page_ = super_page + kPartitionPageSize;  // 跳过元数据页
    pages_end_ = super_page + kSuperPageSize;
  }
  char* start = next_page_;
  next_page_ += bytes;

  SuperPageHeader* header = HeaderFromPtr(start);
  size_t first = (start - reinterpret_cast<char*>(header)) >> kPartitionPageShift;
  SlotSpanMetadata* span = &header->spans[first];
  span->freelist_head = nullptr;
  span->bucket = bucket;
  span->num_allocated_slots = 0;
  span->num_unprovisioned_slots = bucket->slots_per_span;
  span->page_offset = 0;
  for (uint16_t i = 1; i < bucket->num_partition_pages; ++i)
    header->spans[first + i].page_offset = i;
  return span;
}

void PartitionRoot::ProvisionMoreSlots(SlotSpanMetadata* span) {
  DCHECK(!span->freelist_head);
  DCHECK(span->num_unprovisioned_slots > 0);
  size_t slot_size = span->bucket->slot_size;
  size_t provisioned = span->bucket->slots_per_span - span->num_unprovisioned_slots;
  // 每次大约供给一个系统页的 slot，至少 1 个。
  size_t count = kSystemPageSize / slot_size;
  if (count == 0)
    count = 1;
  if (count > span->num_unprovisioned_slots)
    count = span->num_unprovisioned_slots;
  char* first = SpanStart(span) + provisioned * slot_size;
  // 逆序压栈，使链表按地址递增顺序弹出（有利于缓存局部性）。
  for (size_t i = count; i-- > 0;)
    PushFreelist(span, reinterpret_cast<FreelistEntry*>(first + i * slot_size));
  span->num_unprovisioned_slots -= static_cast<uint32_t>(count);
}

void* PartitionRoot::DirectMap(size_t size) {
  CheckedNumeric<size_t> reservation = size;
  reservation += kPartitionPageSize;  // 元数据页
  reservation += kSystemPageSize - 1;
  size_t total = AlignDown(reservation.ValueOrDie(), kSystemPageSize);
  char* base = static_cast<char*>(AllocPages(total, kSuperPageSize));
  CHECK(base);
  auto* header = reinterpret_cast<SuperPageHeader*>(base);
  header->root = this;
  header->is_direct_map = true;
  header->reservation_size = total;
  header->direct_map_slot_size = total - kPartitionPageSize;
  {
    SpinLockGuard guard(lock_);
    stats_.committed_bytes += total;
    stats_.allocated_bytes += header->direct_map_slot_size;
    ++stats_.allocation_count;
    ++stats_.direct_map_count;
  }
  return base + kPartitionPageSize;
}

void PartitionRoot::Free(void* ptr) {
  if (!ptr)
    return;
  SuperPageHeader* header = HeaderFromPtr(ptr);
  header->root->FreeInternal(ptr, header);
}

void PartitionRoot::FreeInternal(void* ptr, SuperPageHeader* header) {
  if (UNLIKELY(header->is_direct_map)) {
    CHECK(static_cast<char*>(ptr) ==
          reinterpret_cast<char*>(header) + kPartitionPageSize);
    size_t total = header->reservation_size;
    {
      SpinLockGuard guard(lock_);
      stats_.committed_bytes -= total;
      stats_.allocated_bytes -= header->direct_map_slot_size;
      --stats_.allocation_count;
      --stats_.direct_map_count;
    }
    FreePages(header, total);
    return;
  }
  SpinLockGuard guard(lock_);
  SlotSpanMetadata* span = SpanFromPtr(header, ptr);
  PartitionBucket* bucket = span->bucket;
  // 指针必须指向某个 slot 的起始位置。
  size_t offset = static_cast<char*>(ptr) - SpanStart(span);
  CHECK(offset % bucket->slot_size == 0);
  // 最简单的 double free 检测：释放的恰好是空闲链表头。
  auto* entry = static_cast<FreelistEntry*>(ptr);
  CHECK(entry != span->freelist_head);
  CHECK(span->num_allocated_slots > 0);
  PushFreelist(span, entry);
  --span->num_allocated_slots;
  stats_.allocated_bytes -= bucket->slot_size;
  --stats_.allocation_count;
  if (!span->in_active_list) {
    // 满 span 重新有了空闲 slot：放回活跃链表头部，下次分配优先使用。
    span->next_span = bucket->active_head;
    span->in_active_list = true;
    bucket->active_head = span;
  }
}

void* PartitionRoot::Realloc(void* ptr, size_t new_size) {
  if (!ptr)
    return Alloc(new_size);
  size_t old_size = GetAllocatedSize(ptr);
  // 新大小落在同一个 slot 里：原地返回，零拷贝。
  if (new_size <= kMaxBucketedSize && old_size <= kMaxBucketedSize &&
      ActualSize(new_size) == old_size)
    return ptr;
  void* result = Alloc(new_size);
  std::memcpy(result, ptr, old_size < new_size ? old_size : new_size);
  Free(ptr);
  return result;
}

size_t PartitionRoot::ActualSize(size_t size) {
  if (size > kMaxBucketedSize) {
    CheckedNumeric<size_t> total = size;
    total += kPartitionPageSize + kSystemPageSize - 1;
    return AlignDown(total.ValueOrDie(), kSystemPageSize) - kPartitionPageSize;
  }
  return BucketIndexToSlotSize(SizeToBucketIndex(size));
}

size_t PartitionRoot::GetAllocatedSize(const void* ptr) {
  SuperPageHeader* header = HeaderFromPtr(ptr);
  if (header->is_direct_map)
    return header->direct_map_slot_size;
  return SpanFromPtr(header, ptr)->bucket->slot_size;
}

PartitionRoot* PartitionRoot::FromPointer(const void* ptr) {
  return HeaderFromPtr(ptr)->root;
}

PartitionRoot::Stats PartitionRoot::GetStats() {
  SpinLockGuard guard(lock_);
  return stats_;
}

}  // namespace WTF
