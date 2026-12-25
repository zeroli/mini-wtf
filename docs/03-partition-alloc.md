# Step 03：内存层——PartitionAlloc-lite

> tag: `step-03-partition-alloc`

## 本步新增

| 文件 | 作用 | 对应 Chromium |
| --- | --- | --- |
| `wtf/allocator/page_allocator.h/.cc` | 向 OS 申请按 2 MiB 对齐的内存（VirtualAlloc / mmap） | `partition_alloc/page_allocator.h` |
| `wtf/allocator/partition_alloc.h/.cc` | 分区分配器核心：超级页、桶、slot span、空闲链表、直接映射 | `partition_alloc/partition_root.h` 等 |
| `wtf/allocator/partitions.h/.cc` | FastMalloc / Buffer / ArrayBuffer 三个全局分区 | `wtf/allocator/partitions.h` |
| `wtf/allocator/allocator.h` | `USING_FAST_MALLOC`、`DISALLOW_NEW`、`STACK_ALLOCATED` | `wtf/allocator/allocator.h` |

## 1. 为什么浏览器需要自己的分配器

| 目标 | 手段 |
| --- | --- |
| **安全**：UAF 后，攻击者常用"同大小的另一种对象"占位，造成类型混淆 | 按**分区 + 大小桶**隔离：不同分区/不同大小的对象永不共享内存 |
| **安全**：篡改空闲链表可实现任意地址写 | 链表指针**编码**存储 + **影子值**校验 + 同超级页校验 |
| **性能**：分配/释放是最热的操作之一 | 快路径只有"查桶 → 弹出链表头"，几条指令 |
| **性能**：`free(p)` 需要知道 p 的大小 | **地址即元数据**：靠对齐掩码 O(1) 找到元数据，无对象头 |
| **内存**：减少物理内存占用 | 惰性供给：新 span 只把一个系统页的 slot 串进链表 |

## 2. 内存布局

```
超级页 super page（2 MiB，按 2 MiB 对齐）
┌────────────────┬──────────────────────────────┬──────────────────┬─────┐
│ 分区页 0       │ 分区页 1 = 一个 slot span    │ 分区页 2..6      │ ... │
│ (元数据)       │ bucket=32B，切成 512 个 slot │ bucket=20480B    │     │
│ SuperPageHeader│ [slot][slot][slot]...        │ 5 页切成 4 个 slot│     │
│ spans[128]     │                              │                  │     │
└────────────────┴──────────────────────────────┴──────────────────┴─────┘
```

- **super page**：2 MiB，按 2 MiB 对齐，是向 OS 申请内存的单位。
- **partition page**：16 KiB，超级页被切成 128 个分区页；**第 0 页存放元数据**。
- **slot span**：1~16 个连续分区页，归属于一个 bucket，被切成等大的 slot。
- **bucket**：一种 slot 大小。16~128 每 16 字节一档，之后每个 2 的幂区间 4 档
  （如 128 < size ≤ 256 时为 160/192/224/256），内部碎片 ≤ 25%。共 44 个桶。

### 从指针找到元数据（PartitionAlloc 最核心的技巧）

```cpp
header = p & ~(2MiB - 1);                 // 超级页起点 = 元数据所在处
index  = (p - header) >> 14;              // 第几个分区页
span   = &header->spans[index];
span  -= span->page_offset;               // 多页 span：回到首页的元数据
```

全程只有位运算，没有哈希查找，也不需要在对象前面放头部（对象头会被溢出覆盖，是
传统 malloc 的经典攻击面）。

## 3. 分配快路径与慢路径

```cpp
void* Alloc(size) {
  if (size > 64KiB) return DirectMap(size);           // 大对象单独映射
  bucket = &buckets_[SizeToBucketIndex(size)];         // 纯计算
  span = bucket->active_head;
  if (LIKELY(span && span->freelist_head))
    return PopFreelist(span);                          // 快路径
  return AllocSlowPath(bucket);                        // NOINLINE 冷路径
}
```

慢路径依次尝试：活跃链表中其他有空闲的 span → 有"未供给"slot 的 span（惰性供给）
→ 从当前超级页切出新 span → 申请新超级页。已满的 span 会被移出活跃链表，
当其中有 slot 被释放时再插回链表头部。

## 4. 空闲链表加固

```cpp
entry->encoded_next = bswap64(next);    // 字节翻转
entry->shadow       = ~encoded_next;    // 影子值
```

弹出时：
1. `CHECK(shadow == ~encoded_next)`：UAF 写、越界写破坏了空闲 slot → 立即崩溃；
2. `CHECK(next 与 entry 在同一超级页)`：伪造的链表指针无法指向别处；
3. 弹出后清零这两个字段，避免把堆地址信息泄漏给新对象的使用者。

释放时：`CHECK(entry != freelist_head)` 检测最常见的连续 double free；
`CHECK(offset % slot_size == 0)` 拒绝释放对象内部指针。

## 5. 分区与类级分配宏

```cpp
class Foo {
  USING_FAST_MALLOC(Foo);   // new Foo → Partitions::FastMalloc
};
```

`Vector`、`HashTable`、`StringImpl` 的后备存储将使用 **Buffer 分区**（step 05 起），
它们的大小由网页数据决定，与普通对象隔离。`Partitions::BufferPotentialCapacity(n)`
返回"申请 n 字节实际能得到多少"，Vector 扩容时会把 slot 的零头也作为容量用上。

## 6. 与真实 PartitionAlloc 的差距

- 无保护页（guard page）与 GigaCage（预留的巨大地址空间池）；
- 无每线程缓存 ThreadCache（真实 PA 的快路径甚至不需要加锁）；
- 空 span 不会 decommit 归还物理内存；
- 没有 BackupRefPtr / MiraclePtr 等 UAF 缓解机制。

## 测试

`tests/partition_alloc_test.cc`：桶映射对 1..65536 每个大小都是"最小可装下的桶"、
LIFO 复用、跨多个超级页的 6.5 万次分配、直接映射与提交量回收、Realloc 原地扩展、
double free / 空闲链表篡改 / 内部指针释放均触发 CHECK、4 线程并发压力测试、
`USING_FAST_MALLOC` 与分区隔离。
