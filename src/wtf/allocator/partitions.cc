#include "wtf/allocator/partitions.h"

#include "wtf/std_lib_extras.h"

namespace WTF {

// 分区以永不析构的函数内静态对象实现：首次使用时线程安全地构造。
PartitionRoot* Partitions::FastMallocPartition() {
  DEFINE_STATIC_LOCAL(PartitionRoot, root, ("FastMalloc"));
  return &root;
}

PartitionRoot* Partitions::BufferPartition() {
  DEFINE_STATIC_LOCAL(PartitionRoot, root, ("Buffer"));
  return &root;
}

PartitionRoot* Partitions::ArrayBufferPartition() {
  DEFINE_STATIC_LOCAL(PartitionRoot, root, ("ArrayBuffer"));
  return &root;
}

}  // namespace WTF
