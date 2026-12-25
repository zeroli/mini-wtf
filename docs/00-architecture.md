# mini-wtf 总体架构设计

> 本项目是对 Chromium Blink 引擎中 `third_party/blink/renderer/platform/wtf`
> （Web Template Framework，简称 WTF）的一个**学习型**复刻。目标不是逐行搬运，
> 而是用尽量少、但足够真实的 C++17 代码，把 WTF 中"高性能基础库"的核心设计思想
> 一步一步搭建出来，每一步都有独立的 git commit、git tag、中文文档与单元测试。

## 1. WTF 是什么，为什么需要它

Blink 不直接使用 `std::vector` / `std::unordered_map` / `std::string`，而是自己实现
了一整套容器与字符串。原因主要有：

| 诉求 | std 的问题 | WTF 的做法 |
| --- | --- | --- |
| 内存安全与隔离 | 所有对象共用系统 malloc，UAF 可跨类型利用 | PartitionAlloc：按用途分区（FastMalloc / Buffer / ArrayBuffer） |
| 性能 | `unordered_map` 是链式哈希，节点分散，cache 不友好 | 开放寻址 `HashTable`，桶连续存放 |
| 类型特性驱动的优化 | `std::vector` 只能靠 `is_trivially_copyable` | `VectorTraits` 显式声明"可 memcpy 移动""可 memset 清零"等 |
| 字符串 | `std::string` 不共享、不缓存哈希、不区分 Latin-1/UTF-16 | `StringImpl` 引用计数、8/16 位双存储、哈希缓存、原子化 `AtomicString` |
| 线程模型 | 无 | 大部分对象线程不安全但有断言检查；`ThreadSpecific` 存放每线程状态 |
| 回调 | `std::function` 可拷贝、生命周期语义弱 | `OnceCallback` / `RepeatingCallback` + `Bind` 显式表达所有权 |

## 2. 分层架构

```
                ┌──────────────────────────────────────────────┐
  第 6 层 应用   │ functional（Bind/Callback）  BloomFilter/BitVector│
                ├──────────────────────────────────────────────┤
  第 5 层 文本   │ AtomicString  StringBuilder  String  StringView │
                │ StringImpl    UTF-8/UTF-16 编解码  ASCIICType     │
                ├──────────────────────────────────────────────┤
  第 4 层 容器   │ HashMap/HashSet/HashCountedSet/LinkedHashSet    │
                │ HashTable  HashTraits  HashFunctions             │
                │ Vector  Deque  VectorTraits                      │
                ├──────────────────────────────────────────────┤
  第 3 层 对象   │ RefCounted / ThreadSafeRefCounted / scoped_refptr│
                │ WeakPtr                                          │
                ├──────────────────────────────────────────────┤
  第 2 层 内存   │ PartitionAlloc-lite  Partitions  USING_FAST_MALLOC│
                ├──────────────────────────────────────────────┤
  第 1 层 系统   │ Threading（Lock/SpinLock/ThreadSpecific/主线程） │
                ├──────────────────────────────────────────────┤
  第 0 层 基础   │ 编译器宏  断言(CHECK/DCHECK)  type_traits        │
                │ math_extras  bits  CheckedNumeric                │
                └──────────────────────────────────────────────┘
```

上层只依赖下层，绝不反向依赖。这与 Blink 的 GN 依赖规则一致。

## 3. 目录约定

```
mini-wtf/
├── CMakeLists.txt        # 构建：静态库 wtf + 测试程序 wtf_unittests
├── build.ps1             # Windows 下一键构建并运行测试
├── docs/                 # 每一步一篇中文文档 NN-xxx.md
├── src/wtf/              # 源码，命名风格对齐 Blink（snake_case 文件名）
│   ├── allocator/        # 分区分配器
│   └── text/             # 字符串相关
└── tests/                # 自研轻量测试框架 + 各模块单元测试
```

- 命名空间统一为 `WTF`，与 Blink 一致；常用类型通过 `using WTF::Vector;` 导出到全局。
- 头文件 include 路径以 `src/` 为根：`#include "wtf/vector.h"`。
- 不依赖任何第三方库（测试框架也是自己写的），只依赖 C++17 标准库。

## 4. 实施路线（每步 = 1 个 commit + 1 个 tag + 1 篇文档 + 单元测试）

| 步骤 | tag | 内容 |
| --- | --- | --- |
| 00 | `step-00-scaffold` | 工程骨架、CMake、自研测试框架、本架构文档 |
| 01 | `step-01-base` | 编译器宏、断言 CHECK/DCHECK、type_traits、math_extras、CheckedNumeric |
| 02 | `step-02-threading` | Lock/SpinLock/ThreadSpecific/IsMainThread/ThreadChecker |
| 03 | `step-03-partition-alloc` | PartitionAlloc-lite：桶、slot span、freelist、Partitions、USING_FAST_MALLOC |
| 04 | `step-04-ref-counted` | RefCounted、ThreadSafeRefCounted、scoped_refptr、WeakPtr |
| 05 | `step-05-vector` | VectorTraits、VectorBuffer（内联容量）、Vector |
| 06 | `step-06-deque` | 环形缓冲区 Deque |
| 07 | `step-07-hash-traits` | 哈希函数（整数/指针/StringHasher）、HashTraits |
| 08 | `step-08-hash-table` | 开放寻址 HashTable（双重哈希、墓碑、rehash）、HashSet |
| 09 | `step-09-hash-map` | HashMap、HashCountedSet、HashTranslator 异构查找 |
| 10 | `step-10-linked-hash-set` | 保持插入顺序的 LinkedHashSet |
| 11 | `step-11-unicode` | ASCIICType、UTF-8 ⇄ UTF-16 编解码 |
| 12 | `step-12-string-impl` | StringImpl（8/16 位、尾随分配、哈希缓存）、StringView |
| 13 | `step-13-string` | WTF::String 的查找/截取/大小写/分割/数字转换 |
| 14 | `step-14-atomic-string` | AtomicString 与每线程 AtomicStringTable |
| 15 | `step-15-string-builder` | StringBuilder（按需升级到 16 位）、字符串拼接 |
| 16 | `step-16-functional` | OnceCallback / RepeatingCallback / BindOnce / BindRepeating |
| 17 | `step-17-bit-vector-bloom-filter` | BitVector（内联小位图）、BloomFilter |
| 18 | `step-18-benchmark` | 与 std 容器的微基准对比、全书总结 |

## 5. 测试策略

- `tests/mini_test.h`：约 200 行的 gtest 风格框架，支持 `TEST`、`EXPECT_*`、
  `ASSERT_*`、`--filter=`，用于学习"测试框架如何自注册"。
- 每个模块一个 `xxx_test.cc`，统一链接进 `wtf_unittests`，由 CTest 运行。
- 测试重点放在**边界条件**：扩容、墓碑复用、8→16 位升级、跨线程引用计数等。

## 6. 构建

```powershell
# 需要 GCC(MinGW) + CMake + Ninja，路径可在 build.ps1 中调整
./build.ps1          # 配置 + 编译 + 运行全部测试
./build.ps1 -Filter Vector   # 只运行名字包含 Vector 的测试
```
