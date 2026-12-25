#include "wtf/allocator/page_allocator.h"

#include <cstdint>

#include "wtf/assertions.h"
#include "wtf/math_extras.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/mman.h>
#endif

namespace WTF {

#if defined(_WIN32)

void* AllocPages(size_t size, size_t alignment) {
  DCHECK(IsPowerOfTwo(alignment));
  // Windows 无法"只释放保留区的一部分"，所以采用经典技巧：
  //   1. 先保留 size + alignment 的地址空间，算出其中对齐的地址；
  //   2. 释放整块保留区；
  //   3. 立即在对齐地址处重新申请 size 字节。
  // 第 2、3 步之间若被其他线程抢占了这段地址就重试。
  for (int attempt = 0; attempt < 16; ++attempt) {
    void* probe =
        VirtualAlloc(nullptr, size + alignment, MEM_RESERVE, PAGE_NOACCESS);
    if (!probe)
      return nullptr;
    uintptr_t aligned =
        AlignUp(reinterpret_cast<uintptr_t>(probe), alignment);
    VirtualFree(probe, 0, MEM_RELEASE);
    void* result = VirtualAlloc(reinterpret_cast<void*>(aligned), size,
                                MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (result) {
      DCHECK_EQ(reinterpret_cast<uintptr_t>(result), aligned);
      return result;
    }
  }
  return nullptr;
}

void FreePages(void* address, size_t size) {
  BOOL ok = VirtualFree(address, 0, MEM_RELEASE);
  CHECK(ok);
}

#else

void* AllocPages(size_t size, size_t alignment) {
  DCHECK(IsPowerOfTwo(alignment));
  // POSIX 可以部分 munmap：多申请 alignment，然后把首尾多余部分切掉。
  size_t total = size + alignment;
  void* raw = mmap(nullptr, total, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (raw == MAP_FAILED)
    return nullptr;
  uintptr_t base = reinterpret_cast<uintptr_t>(raw);
  uintptr_t aligned = AlignUp(base, alignment);
  if (aligned > base)
    munmap(raw, aligned - base);
  uintptr_t end = base + total;
  if (end > aligned + size)
    munmap(reinterpret_cast<void*>(aligned + size), end - aligned - size);
  return reinterpret_cast<void*>(aligned);
}

void FreePages(void* address, size_t size) {
  CHECK(munmap(address, size) == 0);
}

#endif

}  // namespace WTF
