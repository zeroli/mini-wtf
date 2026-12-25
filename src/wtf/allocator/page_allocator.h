// 页级内存分配：直接向操作系统申请/归还按指定对齐的大块内存。
//
// PartitionAlloc 的一切都建立在"按 2MiB 对齐的超级页（super page）"之上，
// 而 malloc 无法保证这么大的对齐，所以必须直接调用 VirtualAlloc / mmap。
#ifndef WTF_ALLOCATOR_PAGE_ALLOCATOR_H_
#define WTF_ALLOCATOR_PAGE_ALLOCATOR_H_

#include <cstddef>

namespace WTF {

// 申请 size 字节、按 alignment（2 的幂，且是系统页大小的倍数）对齐的可读写内存。
// 内存内容保证为 0。失败时返回 nullptr。
void* AllocPages(size_t size, size_t alignment);

// 归还 AllocPages 得到的内存，size 必须与申请时一致。
void FreePages(void* address, size_t size);

}  // namespace WTF

#endif  // WTF_ALLOCATOR_PAGE_ALLOCATOR_H_
