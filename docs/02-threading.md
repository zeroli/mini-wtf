# Step 02：线程层——线程身份、锁、ThreadSpecific

> tag: `step-02-threading`

## 本步新增

| 文件 | 作用 | 对应 Chromium |
| --- | --- | --- |
| `wtf/threading.h/.cc` | `CurrentThread()`、`IsMainThread()`、`ThreadChecker` | `wtf/threading.h`、`base/threading/thread_checker.h` |
| `wtf/threading_primitives.h` | `Lock`、`SpinLock`、`AutoLock` | `base/synchronization/lock.h`、PartitionAlloc `SpinningMutex` |
| `wtf/thread_specific.h/.cc` | `ThreadSpecific<T>` 每线程实例 | `wtf/thread_specific.h` |
| `wtf/wtf.h` | 新增 `WTF::Initialize()`，记录主线程 | `wtf/wtf.cc` |

## 1. Blink 的线程模型：线程亲和 + 断言，而不是到处加锁

Blink 的 DOM、`String`、`AtomicString` 都**不是线程安全的**。原因很简单：
引用计数如果用原子操作，每次拷贝 String 都要付出 `lock xadd` 的代价（几十个周期，
且会让缓存行在核心间来回迁移）。Blink 的选择是：

- 对象默认只能在创建它的线程上使用；
- 用 `ThreadChecker` + `DCHECK` 在开发期抓住违规访问；
- 真正需要跨线程共享的对象，显式使用 `ThreadSafeRefCounted`（step 04）、
  `CrossThreadCopier` 等机制。

`CurrentThread()` 返回一个从 1 递增的小整数，存放在 `thread_local` 变量中，
首次访问后只是一次 TLS 读取（x86-64 上通常是一条 `mov %fs:offset` / `%gs` 指令）。

## 2. Lock 与 SpinLock

```cpp
ALWAYS_INLINE void Acquire() {
  if (LIKELY(!locked_.exchange(true, std::memory_order_acquire)))
    return;          // 快路径：无竞争，一次原子交换
  AcquireSlow();     // 慢路径：NOINLINE，TTAS 自旋 + yield
}
```

要点：
- **acquire / release 内存序**：加锁用 acquire，解锁用 release，保证临界区内的读写
  不会被重排到锁外。比默认的 `seq_cst` 更便宜（ARM 上差异明显）。
- **TTAS（Test-and-Test-and-Set）**：等待时先用只读 `load` 自旋。只读访问让缓存行停留
  在 Shared 状态；若一直用 `exchange` 自旋，每次都是写操作，会让缓存行在所有等待核心间
  疯狂失效（cache line ping-pong）。
- **PAUSE 指令**：提示 CPU 当前在自旋，降低功耗，并避免退出自旋时因内存序推测失败
  导致的流水线清空。
- 自旋 64 次仍未成功就 `yield()`，避免在锁持有者被抢占时白白烧 CPU。

`Lock` 在 DCHECK 构建下记录持有者线程，从而支持 `AssertAcquired()`——这是 Chromium
代码里非常常见的"文档化 + 校验"手法：函数要求调用者已持锁时，在开头写一行
`lock_.AssertAcquired();`。

## 3. ThreadSpecific<T>

```
  ThreadSpecific<A> a;  key = 0          线程 1 的 t_slots: [A*, B*]
  ThreadSpecific<B> b;  key = 1          线程 2 的 t_slots: [A*]   (B 尚未访问)
```

- 每个 `ThreadSpecific` 构造时领取一个全局递增的 **key**；
- 每个线程有一个 `thread_local` 的槽数组，`slots[key]` 存放该线程的 `T*`；
- 首次访问时惰性 `new T()`（冷路径 `NOINLINE`），线程退出时槽数组的析构函数逆序
  `delete` 所有实例。

这正是 `pthread_key_create` / `TlsAlloc` 的原理。Blink 真实实现直接使用 OS 的 TLS key，
并针对主线程做了优化：主线程的值存放在 `ThreadSpecific` 对象内部，避免 TLS 查找。
后续 step 14 的 `AtomicStringTable` 就是一个每线程对象。

> **修正（step 13 之后）**：最初的槽数组是一个带析构函数的 `thread_local ThreadSlots`。
> 在 MinGW 上，`thread_local` 由 emutls 模拟，线程退出时 emutls 可能**先释放变量存储，
> 再运行析构函数**，导致析构函数读到已释放的内存。这个问题只在 gdb 的调试堆下才暴露
> （指针变成 `0xfeeefeeefeeefeee`）。现在非 MSVC 平台改为 `pthread_key_create`，
> 由 key 析构函数 `delete` 槽数组；MSVC 仍使用 `thread_local`。
> 教训：带非平凡析构函数的 `thread_local` 在跨平台基础库中要慎用，Blink 同样直接使用 OS TLS。

## 测试

`tests/threading_test.cc`：主线程判断、线程 ID 唯一性、ThreadChecker 解绑/重绑、
4 线程 × 2 万次对 `Lock`/`SpinLock` 保护的非原子计数器自增（结果必须精确）、
`Try()` 语义、ThreadSpecific 的每线程隔离与线程退出时的析构。
