// 类级别的分配策略宏，声明"这个类型的对象应该如何被分配"。
//
//   USING_FAST_MALLOC(T)  ：new T 走 FastMalloc 分区，而不是系统 malloc。
//   DISALLOW_NEW()        ：禁止单独 new，只能作为其他对象的成员或放在容器里。
//   STACK_ALLOCATED()     ：只能在栈上使用（Blink 中还配合 clang 插件做静态检查）。
//
// 这些宏是 Blink 代码可读性的一部分：看到类定义的第一行就知道它的生命周期模型。
#ifndef WTF_ALLOCATOR_ALLOCATOR_H_
#define WTF_ALLOCATOR_ALLOCATOR_H_

#include <cstddef>
#include <new>

#include "wtf/allocator/partitions.h"

#define USING_FAST_MALLOC(type)                                     \
 public:                                                            \
  void* operator new(size_t size) {                                 \
    return ::WTF::Partitions::FastMalloc(size, #type);              \
  }                                                                 \
  void operator delete(void* p) { ::WTF::Partitions::FastFree(p); } \
  void* operator new[](size_t size) {                               \
    return ::WTF::Partitions::FastMalloc(size, #type "[]");         \
  }                                                                 \
  void operator delete[](void* p) { ::WTF::Partitions::FastFree(p); } \
  void* operator new(size_t, void* p) { return p; }                 \
  void* operator new[](size_t, void* p) { return p; }               \
                                                                    \
 private:                                                           \
  using WtfUsingFastMallocForceSemicolon = int

#define DISALLOW_NEW()                                     \
 public:                                                   \
  void* operator new(size_t) = delete;                     \
  void* operator new[](size_t) = delete;                   \
  void* operator new(size_t, void* p) { return p; }        \
                                                           \
 private:                                                  \
  using WtfDisallowNewForceSemicolon = int

#define STACK_ALLOCATED()                                  \
 public:                                                   \
  using IsStackAllocatedTypeMarker = int;                  \
                                                           \
 private:                                                  \
  void* operator new(size_t) = delete;                     \
  void* operator new(size_t, void*) = delete;              \
  using WtfStackAllocatedForceSemicolon = int

#endif  // WTF_ALLOCATOR_ALLOCATOR_H_
