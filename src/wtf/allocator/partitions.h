// Partitions：Blink 使用的几个全局分区。
//
// Blink 把不同用途的内存放进不同分区，使得某一类对象的 UAF / 溢出
// 很难被用来篡改另一类对象：
//   - FastMalloc 分区：普通的 C++ 对象（通过 USING_FAST_MALLOC 接入）。
//   - Buffer 分区：Vector / HashTable / StringImpl 的后备存储（大小由数据决定，
//     最容易被攻击者控制，因此与对象隔离）。
//   - ArrayBuffer 分区：JS 可直接读写的原始字节。
// （DOM 节点等由 Oilpan GC 管理，不在 PartitionAlloc 中。）
#ifndef WTF_ALLOCATOR_PARTITIONS_H_
#define WTF_ALLOCATOR_PARTITIONS_H_

#include <cstddef>

#include "wtf/allocator/partition_alloc.h"

namespace WTF {

class Partitions {
 public:
  static PartitionRoot* FastMallocPartition();
  static PartitionRoot* BufferPartition();
  static PartitionRoot* ArrayBufferPartition();

  // type_name 在 Blink 中用于堆分析（heap profiler），这里仅作文档用途。
  static void* FastMalloc(size_t size, const char* type_name = nullptr) {
    return FastMallocPartition()->Alloc(size);
  }
  static void* FastZeroedMalloc(size_t size, const char* type_name = nullptr) {
    return FastMallocPartition()->AllocZeroed(size);
  }
  static void FastFree(void* p) { PartitionRoot::Free(p); }

  static void* BufferMalloc(size_t size, const char* type_name = nullptr) {
    return BufferPartition()->Alloc(size);
  }
  static void* BufferTryRealloc(void* p, size_t size,
                                const char* type_name = nullptr) {
    return BufferPartition()->Realloc(p, size);
  }
  static void BufferFree(void* p) { PartitionRoot::Free(p); }
  // 申请 size 字节时实际能拿到的容量；Vector 扩容时据此"白拿"slot 中的零头。
  static size_t BufferPotentialCapacity(size_t size) {
    return PartitionRoot::ActualSize(size);
  }
};

}  // namespace WTF

#endif  // WTF_ALLOCATOR_PARTITIONS_H_
