# Step 17：BitVector 与 BloomFilter

> tag: `step-17-bit-vector-bloom-filter`

## 本步新增

| 文件 | 作用 | 对应 Chromium / WebKit |
| --- | --- | --- |
| `wtf/bit_vector.h/.cc` | 带内联小位图的可变长位向量 | `wtf/bit_vector.h/.cc`（WebKit `WTF/BitVector.h`） |
| `wtf/bloom_filter.h` | 位版 `BloomFilter` 与计数版 `CountingBloomFilter` | `wtf/bloom_filter.h`（WebKit `WTF/BloomFilter.h`） |
| `tests/bit_vector_bloom_filter_test.cc` | 单元测试 | `bit_vector_test.cc` / `bloom_filter_test.cc` |

两者都是"用位换时间/空间"的小工具，在渲染引擎热路径中被大量使用。

---

## 1. BitVector：一个字里装下两种表示

### 1.1 布局

`sizeof(BitVector) == sizeof(void*)`，唯一的字段 `bits_or_pointer_` 有两种解释：

```
内联模式（最高位 = 1）
  63                                                   0
  ┌─┬─────────────────────────────────────────────────┐
  │1│ b62 ............................................ b0 │   ← 63 位数据，零分配
  └─┴─────────────────────────────────────────────────┘

外联模式（最高位 = 0）
  ┌─┬─────────────────────────────────────────────────┐
  │0│          (OutOfLineBits*) >> 1                  │
  └─┴─────────────────────────────────────────────────┘
                     │ << 1
                     ▼
       ┌──────────┬────────┬────────┬─────┐
       │ num_bits │ word 0 │ word 1 │ ... │    一次 FastMalloc（头部 + 尾随数组）
       └──────────┴────────┴────────┴─────┘
```

- **为什么右移一位？** 指针至少按 2 字节对齐，最低位必为 0；右移后最高位一定是 0，
  于是最高位可以当作"内联/外联"的标记。取用时左移一位还原。这就是**指针标记（pointer tagging）**。
- **为什么不用 `std::vector<bool>` / `std::bitset`？** 前者至少 24 字节且总在堆上；后者大小固定。
  编译器、样式系统中大多数位集合不超过 63 位，`BitVector` 让它们完全不分配内存，同时在需要时无缝变大。
- `OutOfLineBits` 用 `alignas(uintptr_t)` 保证 `this + 1` 处的尾随字数组对齐——与 Step 12 中 StringImpl 的"尾随分配"是同一手法。

### 1.2 关键不变式：尾部位恒为 0

外联模式下 `num_bits` 往往不是 64 的倍数，最后一个字中 `num_bits` 之后的位称为"尾部位"。
实现保证它们**永远为 0**：

- `ResizeOutOfLine` 缩小时用掩码清除尾部；
- `QuickSet` 有 `CHECK_LT(bit, size())`；`Merge` 前先 `EnsureSize(other.size())`。

于是 `BitCount()`（逐字 popcount）、`operator==`（逐字比较）都不必再做边界掩码。
`FindBit(start, false)` 查找 0 时会把字取反，此时尾部位变成 1——所以它额外检查结果 `< size()`（测试 `FindBit` 覆盖了此情况，也覆盖了内联标记位不被当作数据）。

### 1.3 API 设计：Quick* 与普通版本

| 方法 | 越界行为 | 用途 |
| --- | --- | --- |
| `QuickGet/QuickSet/QuickClear` | `CHECK` 失败 | 调用者已知大小的热循环 |
| `Get` | 返回 `false` | "不存在即为 0" 的稀疏语义 |
| `Set` | 自动扩容（**按倍数增长**） | 逐个递增设置时摊还 O(1) |
| `Clear` | no-op | |
| `EnsureSize` / `Resize` | 只增 / 可增可减 | `Resize` 缩到 63 位以内会回到内联并释放内存 |

Blink 的 Quick* 在越界时是 `SECURITY_DCHECK`；本项目改为 `CHECK`，与 Step 05 Vector 的越界策略一致。

### 1.4 集合运算

`Merge`（并）、`Filter`（交）、`Exclude`（差）都按字进行，两边都是内联时只需一条指令：

```cpp
if (IsInline() && other.IsInline()) {
  bits_or_pointer_ |= other.bits_or_pointer_;   // 两边标记位都是 1，或之后仍是 1
  return;
}
```

内联模式下 `Filter` 需要特意保留标记位（`& (other | kInlineMarker)`），`Exclude` 使用"已剥掉标记"的 `WordAt()`，因此标记位不会被清掉。

---

## 2. BloomFilter：只会说"可能有"和"肯定没有"

### 2.1 原理

一个 m 位的表，每个元素用 k 个哈希函数映射到 k 个位置：

- `Add(x)`：把 k 个位置置 1；
- `MayContain(x)`：k 个位置**全为 1** 才返回 true。

因此**没有假阴性**（加过的元素对应位置一定全是 1），但有假阳性（其他元素恰好把这些位置都置了 1）。
插入 n 个元素后的假阳性率约为 **p ≈ (1 − e^(−kn/m))^k**。

### 2.2 Blink 的选择：k = 2，且两个位置来自同一个哈希

```cpp
First(hash)  = hash & 0xFFF;          // 位 [0, 12)
Second(hash) = (hash >> 12) & 0xFFF;  // 位 [12, 24)
```

- 字符串的哈希已缓存在 `StringImpl` 中（AtomicString 入表时必然已计算），所以 Add/MayContain **不需要计算任何哈希**，
  只有两次取模（按位与）和两次内存访问。
- k = 2 不是理论最优（m/n = 16 时最优 k ≈ 11），但每多一个 k 就多一次随机访存；对于"快速排除"场景，2 已经足够好。
- 本项目的 StringImpl 哈希只有 **24 位**（高 8 位是标志位，见 Step 12），因此用不重叠的两个 12 位片段，
  并用 `static_assert(keyBits <= 12)` 保护。Blink 的哈希是 32 位，使用 `hash` 与 `hash >> 16`。

测试 `FalsePositiveRateNearTheory`：m = 4096、n = 256 时理论 p ≈ 1.4%，10000 次探测的实测值断言低于 3%。

### 2.3 计数版本：为了支持 Remove

位版 BloomFilter 无法删除（清掉一位可能影响其他元素）。`CountingBloomFilter` 每个槽位是 8 位计数器：

```cpp
Add:    ++table_[First(h)];  ++table_[Second(h)];
Remove: --table_[First(h)];  --table_[Second(h)];
MayContain: table_[First(h)] && table_[Second(h)]
```

**饱和计数**：计数器到 255 后既不增也不减。如果饱和后仍允许减，当真实次数 > 255 时，计数会被减回 0，
产生**假阴性**——而这是过滤器绝对不允许的错误。饱和只会让该槽位永远"可能有"，即退化为更多假阳性，仍然正确。
测试 `SaturatedCountersNeverReturnToZero` 验证了这一点。

### 2.4 真实用途：CSS 祖先过滤器（SelectorFilter）

匹配后代选择器 `.sidebar .menu a` 时，朴素做法是对每个 `<a>` 向上遍历所有祖先。Blink 的做法：

1. 样式计算按 DOM 先序遍历。进入元素时，把它的 tag、id、每个 class 的哈希 `Add` 进计数过滤器；离开子树时 `Remove`。
2. 预处理每条规则时，提取其"祖先部分"的若干标识符哈希（`.sidebar`、`.menu`）。
3. 匹配某元素前，先对这些哈希调用 `MayContain`：只要有一个"肯定没有"，整条规则直接跳过。

由于大多数规则都和当前元素的祖先无关，这一步能过滤掉绝大部分昂贵的选择器匹配。测试 `AddRemoveLikeAncestorFilter` 模拟了这个进出子树的过程。

| 类型 | 每槽位 | keyBits = 12 时大小 | 删除 | 典型用途 |
| --- | --- | --- | --- | --- |
| `BloomFilter<12>` | 1 bit | 512 字节 | 不支持 | 静态集合的快速排除、可 `Merge` |
| `CountingBloomFilter<12>` | 8 bit | 4 KB | 支持 | 祖先过滤器（进出子树） |

## 3. 测试要点

- BitVector：大小恰为一个指针；63 位内零分配；第 64 位切换外联且只保留一块内存；递增 `Set` 1 万次重新分配不超过 10 次。
- 拷贝（内联↔外联四种组合）、移动、`Resize` 截断（含截断点在字内部）与回到内联。
- `FindBit` 查 1 / 查 0、跨字、尾部位与内联标记位不被误认。
- `Merge / Filter / Exclude` 在内联、外联、混合情况下的结果与标记位保持；逻辑相等忽略容量。
- BloomFilter：无假阴性、String 与 AtomicString 哈希一致、假阳性率接近理论值、Merge。
- CountingBloomFilter：嵌套 Add/Remove、饱和后永不归零、两个槽位来自哈希中不重叠的位段（高 8 位不参与）。
