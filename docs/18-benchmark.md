# Step 18：微基准与全项目总结

> tag: `step-18-benchmark`

## 本步新增

| 文件 | 作用 |
| --- | --- |
| `benchmarks/wtf_benchmarks.cc` | 20 个"WTF vs std"对照基准，自带极简计时器 |
| `build.ps1` 新增 `-Bench` 开关 | `./build.ps1 -Config Release -Bench [过滤词]` |
| `CMakeLists.txt` | Step 00 已预留：`benchmarks/*.cc` 存在时自动生成 `wtf_benchmarks` 目标 |

前 17 步建出的每一块"为什么要这么设计"，这一步用数字回答。同时也会看到：**每一个优化都是取舍，
没有一个数据结构在所有场景下都更快。**

---

## 1. 方法

```cpp
template <typename Body>
double MeasureNsPerOp(size_t ops, Body body) {
  body();                         // 预热
  for (int i = 0; i < 7; ++i)     // 7 次取最快
    ...
  return best / ops;
}
```

- **取最小值而不是平均值**：噪声（调度、中断、其他进程）只会让时间变长，最小值最接近"代码本身的代价"。
- **`DoNotOptimize`**：`asm volatile("" : : "r,m"(v) : "memory")` 让编译器认为值被读取、内存可能被修改，
  从而不能删除计算，也不能跨越它做常量传播。
- 这是教学用计时器，不做统计检验；真正做性能工作请用 Google Benchmark 或 Chromium 的 perf 测试。

### 1.1 写基准时踩到的三个坑（都已修正，值得记住）

| 现象 | 原因 | 修正 |
| --- | --- | --- |
| `std::function` 创建 + 调用测出 **0.00 ns** | GCC 看穿了局部 `std::function` 的目标，内联并常量折叠了整个循环 | 对回调对象调用 `DoNotOptimize(fn)` 让其"逃逸"；真实代码中回调总是创建在一处、在任务队列另一端运行 |
| `unordered_map` 查找命中只要 3 ns，比 WTF 快一倍 | 查找顺序 == 插入顺序，而节点按插入顺序分配，于是查找变成**顺序访存**，测的是硬件预取器 | 用另一个随机排列做查找 |
| `StringBuilder` 拼 80 KB 比 `std::string` 慢 5 倍 | 不是追加慢：去掉 `ToString()` 后两者持平。80 KB 超过 64 KiB 分桶上限，每次 `ToString()` 都走**直接映射**（`VirtualAlloc` + 缺页 + `VirtualFree`） | 拆成 32 KB / 80 KB 两档，把"悬崖"展示出来 |

基准写错比代码写错更隐蔽——数字永远会打印出来，只是不代表你以为的东西。

---

## 2. 结果

环境：Intel Core Ultra 5 135H，Windows，MinGW g++ 16.2，CMake Release（`-O3 -DNDEBUG`），7 次取最小值。
`std/WTF > 1` 表示 WTF 更快。

| 用例 | WTF ns/op | std ns/op | std/WTF |
| --- | ---: | ---: | ---: |
| `Vector<int,16>` 8× push_back（每个容器） | 3.42 | 284.56 | **83.3×** |
| `Vector<int>` push_back 1M（每元素） | 4.41 | 1.94 | 0.44× |
| `Vector<int>` reserve + push_back 1M | 0.86 | 1.05 | 1.22× |
| `HashMap<int,int>` insert 200K | 35.52 | 83.86 | **2.4×** |
| `HashMap<int,int>` find 命中 | 7.48 | 5.87 | 0.78× |
| `HashMap<int,int>` find 未命中 | 11.63 | 6.92 | 0.59× |
| `HashSet<int>` insert + erase 200K | 45.79 | 90.91 | **2.0×** |
| `Deque<int>` FIFO 队列（窗口 64） | 1.76 | 1.38 | 0.78× |
| `AtomicString ==`（同内容，约 40 字符） | 0.06 | 2.86 | **50×** |
| `HashMap<AtomicString,int>` find | 1.89 | 22.90 | **12×** |
| `AtomicString(chars)`（表中已存在） | 76.97 | 28.29 | 0.37× |
| StringBuilder 4K×8 字符 + ToString（32 KB） | 4.92 | 2.45 | 0.50× |
| StringBuilder 10K×8 字符 + ToString（80 KB） | 12.16 | 2.25 | 0.19× |
| StringBuilder AppendNumber 10K | 7.43 | 9.85 | 1.3× |
| FastMalloc/FastFree 8..256 B 批量 100K | 17.85 | 76.88 | **4.3×** |
| FastMalloc/FastFree 64 B 成对 | 16.20 | 27.20 | 1.7× |
| `BindOnce(f,a,b)` + `Run(c)` | 21.03 | 25.54 | 1.2× |
| `RepeatingCallback::Run`（仅调用） | 11.20 | 1.15 | 0.10× |
| BitVector 小位图创建 + 置位 | 2.10 | 26.74 | **12.7×** |
| BitVector 1M 位 BitCount（每位） | 0.02 | 0.79 | **48×** |

（`std` 一侧的 `malloc` 是 Windows UCRT 堆，比 glibc/jemalloc 慢不少；换到 Linux 上 std 的数字会好看很多。
**比值只对本机有意义，趋势才是重点。**）

---

## 3. 逐项解读

### 3.1 赢在哪里：避免分配、避免重复计算

- **内联缓冲区（Step 05）**：`Vector<int,16>` 在栈上放 16 个元素，短命小容器**零堆分配**；
  `std::vector` 每次都要 `malloc/free`。Blink 中大量 `Vector<T, 8>`、`Vector<T, 32>` 就是为此。
- **BitVector 内联（Step 17）**：同理，63 位以内只是一个机器字；`std::vector<bool>` 至少一次分配。
  `BitCount` 逐字 `popcount`，而 `std::count` 在 `vector<bool>` 上逐位迭代。
- **AtomicString（Step 14）**：去重之后，相等比较就是**一次指针比较**，与长度无关；
  作为 HashMap 键时直接使用 StringImpl 中**缓存的哈希**，`std::hash<std::string>` 每次查找都重新哈希整个串
  并在命中后再 `memcmp` 一遍。DOM 的标签名、属性名、CSS 属性名全部是 AtomicString，这是 Blink 最重要的优化之一。
- **开放寻址（Step 08）**：`insert` 快 2.4×——没有每节点一次的 `malloc`，桶数组连续。
- **PartitionAlloc（Step 03）**：按大小分桶 + 空闲链表，分配一次只是"弹出链表头"。批量分配/释放快 4×。
- **整数转字符串（Step 15）**：`AppendNumber` 直接写入构建缓冲区；`std::to_string` 先造一个临时 `std::string`。

### 3.2 输在哪里：每一项都是有意识的取舍

| 输掉的用例 | 原因 | 为什么 Blink 仍然这么做 |
| --- | --- | --- |
| `Vector` 无 reserve 的 1M push_back | 增长率 1.25×（`std::vector` 是 2×），约 60 次扩容 vs 20 次；4 MB 的缓冲区每次扩容都走直接映射 | 内存优先：2× 增长平均浪费 25% 容量，1.25× 约 10%。浏览器里有百万个 Vector；**预留容量后 WTF 反而更快**（第三行） |
| HashMap 查找 | 装载因子 ≤ 50% + 双重哈希：命中时第一个槽通常就对，但槽位随机分布在比 std 大的表里，缓存不命中更多；未命中时要一路探测到空槽 | `int` 键不是 Blink 的主战场；主力键是指针和 AtomicString，后者靠缓存哈希大幅领先（12×） |
| `Deque` | 环形缓冲每次 `push/pop` 都要处理下标回绕；`std::deque` 分块数组在纯队列场景下也很快 | 内存连续、可 `reserve`、迭代器简单；Blink 用它做任务队列 |
| `AtomicString(chars)` 构造 | 要哈希全部字符、在全局表中查找（含比较）、调整引用计数 | **一次付费、处处受益**：解析器创建一次，之后成千上万次比较与查找都是 O(1) |
| StringBuilder + ToString | `ToString()` 把可变缓冲区**拷贝**为不可变 StringImpl；80 KB 越过 64 KiB 走直接映射，悬崖明显 | 不可变 + 引用计数的 String 可以零拷贝地到处共享、跨线程安全读取。真实 PartitionAlloc 有直接映射缓存与更大的桶，悬崖要平缓得多 |
| `FastMalloc` 成对 64 B | 每次 Alloc/Free 都获取 `SpinLock`（两次原子操作） | 真实 PartitionAlloc 有**每线程缓存（ThreadCache）**，热路径完全无锁——这是本项目刻意省略的部分 |
| `RepeatingCallback::Run` | `Run()` 先拷贝一份 `scoped_refptr`（原子加 + 原子减），防止回调在运行中销毁自身 | 与 Chromium 完全一致（还为 MiraclePtr 保护 `Unretained` 参数）；回调的典型成本是"投递一个任务"，相比之下 10 ns 可忽略 |

**结论**：WTF 的优势集中在"浏览器的真实负载"——大量短命小容器、海量字符串比较、频繁的小对象分配。
在通用 benchmark 的"大批量单一操作"上输给 std 并不意外，因为 std 优化的是通用场景，而 WTF 优化的是 Blink。

---

## 4. 全项目回顾

### 4.1 分层地图

```
┌────────────────────────────────────────────────────────────────┐
│  回调层   functional（BindOnce/Repeating, WeakPtr 取消）  [16]   │
│  工具     BitVector / BloomFilter                         [17]   │
├────────────────────────────────────────────────────────────────┤
│  文本层   StringBuilder [15]                                     │
│           AtomicString + AtomicStringTable [14]                  │
│           String [13]  ←  StringImpl / StringView [12]           │
│           Unicode / ASCII 快速路径 / UTF-8 [11]                   │
├────────────────────────────────────────────────────────────────┤
│  容器层   LinkedHashSet [10]  HashMap/HashCountedSet [09]         │
│           HashTable/HashSet [08]  ←  HashTraits/哈希函数 [07]      │
│           Deque [06]  Vector/VectorTraits [05]                    │
├────────────────────────────────────────────────────────────────┤
│  对象层   RefCounted / ThreadSafeRefCounted / WeakPtr [04]        │
│  内存层   PartitionAlloc-lite（分桶、slot span、直接映射）[03]      │
│  线程层   线程身份、SpinLock/Mutex、ThreadSpecific [02]            │
│  基础层   宏、CHECK/DCHECK、math_extras、CheckedNumeric [01]       │
└────────────────────────────────────────────────────────────────┘
```

依赖严格自下而上：每一层只使用下面的层，这也是本项目的阅读顺序。

### 4.2 贯穿全项目的十个技巧

| # | 技巧 | 出现位置 |
| --- | --- | --- |
| 1 | **用 traits 在编译期选择算法**：可 memcpy 的类型走 memcpy，空值全 0 的表直接 calloc | VectorTraits [05]、HashTraits [07] |
| 2 | **内联小缓冲区**：小规模时零分配 | Vector [05]、BitVector [17]、StringBuilder [15] |
| 3 | **尾随分配**：头部与数据一次分配，少一次间接与一次 malloc | StringImpl [12]、BitVector::OutOfLineBits [17] |
| 4 | **指针/整数标记位**：在已知为 0 的位里存放额外信息 | StringImpl 哈希的标志位 [12]、BitVector [17] |
| 5 | **缓存昂贵的计算结果**：哈希只算一次 | StringImpl [12]、AtomicString [14]、BloomFilter [17] |
| 6 | **驻留（interning）**：用一次查表换无数次 O(1) 比较 | AtomicString [14] |
| 7 | **开放寻址 + 墓碑 + 双重哈希**：连续内存、无节点分配 | HashTable [08] |
| 8 | **按大小分桶的分配器**：O(1) 分配、同类型聚集、隔离防 UAF 利用 | PartitionAlloc [03] |
| 9 | **溢出检查与安全断言**：`CheckedNumeric`、越界 `CHECK`，把内存破坏变成可诊断的崩溃 | 基础层 [01] 及所有容器 |
| 10 | **无虚函数的类型擦除**：函数指针 + 模板生成的 thunk，在编译期拒绝危险用法 | functional [16] |

### 4.3 与真实 Blink/Chromium 的主要差距（进一步学习的方向）

- **Oilpan（cppgc）垃圾回收**：Blink 的 DOM 对象由 GC 管理，`HeapVector`、`HeapHashMap` 与 `Member<T>`
  构成另一套容器族；本项目只实现了非 GC 的 WTF 部分。
- **PartitionAlloc 的完整形态**：ThreadCache、MiraclePtr/BackupRefPtr、GigaCage 地址空间预留、直接映射缓存、
  内存回收（purge/decommit）。
- **SIMD 文本处理**：Blink 用 SSE/NEON 做 ASCII 检测、大小写转换、`Find`。
- **`base::` 的任务系统**：回调真正的价值在 `PostTask`、`SequencedTaskRunner` 与线程池中体现。
- **字符串的更多形态**：`ParkableString`（可压缩到磁盘）、`StringImpl` 的静态字符串表。

### 4.4 建议的练习

1. 给 `PartitionRoot` 加一个每线程缓存（用 Step 02 的 `ThreadSpecific`），观察"64 B 成对"那一行的变化。
2. 把 `Vector` 的增长率改为 2×，同时统计峰值内存，体会速度/内存曲线。
3. 为 `HashTable` 实现线性探测或 Robin Hood 版本，比较"未命中"那一行。
4. 实现一个最简单的 `PostTask` 队列（`Deque<OnceCallback<void()>>` + `Mutex` + 条件变量），把 Step 16 的回调用起来。

---

## 测试要点

本步不新增单元测试；验证方式为：

- Debug 与 Release 两种配置下全部单元测试通过（Debug 227 个，Release 222 个——差额为仅在 DCHECK 开启时编译的死亡测试），零警告；
- 基准程序在两种配置下都能零警告编译，Release 下运行完成；Debug 下会打印"数字无参考价值"的警告。
