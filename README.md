# mini-wtf

一个用于学习的 Blink **WTF**（Web Template Framework）C++17 复刻版本。

- 总体设计见 [docs/00-architecture.md](docs/00-architecture.md)
- 每一步对应一个 git tag（`step-NN-xxx`）和一篇 `docs/NN-xxx.md` 文档，
  可以 `git checkout step-05-vector` 回到任意一步阅读当时的代码。

## 构建

依赖：GCC（MinGW-w64）/ Clang，CMake ≥ 3.16，Ninja。

```powershell
./build.ps1                 # Debug 构建并运行全部单元测试
./build.ps1 -Filter Vector  # 只跑部分测试
./build.ps1 -Config Release -Bench  # Release 构建并运行微基准（见 docs/18）
# 若系统禁止执行脚本：
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

## 文档索引

| 步骤 | 文档 |
| --- | --- |
| 00 | [架构与工程骨架](docs/00-architecture.md) |
| 01 | [基础层：宏、断言、数学、溢出检查](docs/01-base.md) |
| 02 | [线程层：线程身份、锁、ThreadSpecific](docs/02-threading.md) |
| 03 | [内存层：PartitionAlloc-lite](docs/03-partition-alloc.md) |
| 04 | [对象层：引用计数与弱引用](docs/04-ref-counted.md) |
| 05 | [容器层：VectorTraits 与 Vector](docs/05-vector.md) |
| 06 | [容器层：环形缓冲区 Deque](docs/06-deque.md) |
| 07 | [哈希函数与 HashTraits](docs/07-hash-traits.md) |
| 08 | [开放寻址 HashTable 与 HashSet](docs/08-hash-table.md) |
| 09 | [HashMap、HashCountedSet 与 HashTranslator](docs/09-hash-map.md) |
| 10 | [LinkedHashSet 与 VectorBackedLinkedList](docs/10-linked-hash-set.md) |
| 11 | [Unicode 基础：ASCIICType、ASCII 快速路径与 UTF-8 编解码](docs/11-unicode.md) |
| 12 | [StringImpl 与 StringView](docs/12-string-impl.md) |
| 13 | [WTF::String](docs/13-string.md) |
| 14 | [AtomicString 与 AtomicStringTable](docs/14-atomic-string.md) |
| 15 | [StringBuilder](docs/15-string-builder.md) |
| 16 | [OnceCallback / RepeatingCallback 与 Bind](docs/16-functional.md) |
| 17 | [BitVector 与 BloomFilter](docs/17-bit-vector-bloom-filter.md) |
| 18 | [微基准与全项目总结](docs/18-benchmark.md) |
