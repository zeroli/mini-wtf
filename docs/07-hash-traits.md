# Step 07：哈希函数与 HashTraits

> tag: `step-07-hash-traits`

## 本步新增 / 修改

| 文件 | 作用 | 对应 Chromium |
| --- | --- | --- |
| `wtf/hash_functions.h` | `HashInt`、`HashInts`、`HashPointer`、`HashFloat`、`DoubleHash` | `wtf/hash_functions.h` |
| `wtf/hash_table_deleted_value_type.h` | 墓碑标签 `kHashTableDeletedValue` | 同名 |
| `wtf/hash_traits.h` | `HashTraits<T>` 及整数/枚举/浮点/指针/智能指针/pair 特化 | `wtf/hash_traits.h` |
| `wtf/text/wtf_uchar.h` | `LChar` / `UChar` / `UChar32` | `wtf/text/wtf_uchar.h` |
| `wtf/text/string_hasher.h` | `StringHasher`（SuperFastHash） | `wtf/text/string_hasher.h` |
| `wtf/ref_counted.h`（修改） | `scoped_refptr` 增加墓碑构造函数 | — |

## 1. 为什么哈希表需要"特征类"

Step 08 的 `HashTable` 是**开放寻址**：桶数组里直接存值，没有节点、没有链表。
每个桶必须能从值本身判断三种状态：

| 状态 | 含义 | 查找时 | 插入时 |
| --- | --- | --- | --- |
| 空（empty） | 从未用过 | 停止：键不存在 | 可以放入 |
| 墓碑（deleted） | 删除后留下的标记 | **跳过，继续探测** | 可以复用 |
| 正常值 | — | 比较是否相等 | — |

删除时不能直接置空：如果 A、B 冲突，B 排在 A 后面，删掉 A 后置空，再查 B 会在 A 的位置提前停下。
所以每种类型都要挑出两个"不可能是真实键"的值，这就是 `HashTraits` 的职责：

| 类型 | 空值 | 墓碑 | kEmptyValueIsZero |
| --- | --- | --- | --- |
| 整数 | 0 | -1 | ✓ |
| `IntWithZeroKeyHashTraits` | max | max-1 | ✗ |
| 枚举 | 底层 max | 底层 max-1 | ✗ |
| 浮点 | +inf | -inf | ✗ |
| `T*` | nullptr | (T*)-1 | ✓ |
| `scoped_refptr<T>` | nullptr | 内部指针 = -1 | ✓ |
| `unique_ptr<T>` | nullptr | 内部指针 = -1 | ✓ |
| `pair<A,B>` | (空A, 空B) | first 为墓碑 | A、B 都为 ✓ 才 ✓ |

`kEmptyValueIsZero` 是重要的性能开关：为 ✓ 时新表直接用全 0 内存（memset，甚至可以直接用
mmap 来的零页），否则要逐个桶写入空值。这也是 `HashSet<int>` 默认禁止 0 作为键的原因。

**墓碑永不析构**：哈希表销毁时会跳过墓碑桶。所以 `unique_ptr` 可以直接"指向 -1"，
`scoped_refptr` 的墓碑构造函数也不碰引用计数。

## 2. 新版 Blink 的设计：Hash 合并进 Traits

老版 WTF 的哈希容器有三个模板参数：`HashSet<T, HashFunctions = DefaultHash<T>::Hash, Traits = HashTraits<T>>`，
两者经常要配套特化。2022 年后 Blink 把 `GetHash/Equal` 并入 `HashTraits`，本项目沿用：

```cpp
template <> struct HashTraits<Foo> : SimpleClassHashTraits<Foo> {
  static unsigned GetHash(const Foo& f) { return ...; }
};
```

没有特化的类型使用时会得到"不完整类型"的编译错误。

## 3. PeekInType：不花钱的查找

`HashSet<scoped_refptr<Node>>::Contains(node_ptr)` 如果要求参数是 `scoped_refptr`，就会构造一个
临时对象：AddRef + Release，在 `ThreadSafeRefCounted` 上就是两次原子操作。
`PeekInType = const P*` 允许直接用裸指针查找，`GetHash/Equal` 也为裸指针提供重载。

## 4. 整数哈希：为什么不能用恒等函数

表容量是 2 的幂，下标取 `hash & (size - 1)`，**只用低位**。

- 16 字节对齐的指针低 4 位恒为 0，直接使用只能用到 1/16 的桶；
- 测试 `StridedKeysSpreadAcrossLowBits`：步长 16 的 16384 个整数放 1024 个桶，
  恒等哈希最满的桶有 **256** 个，Thomas Wang 混合后不到 48 个（平均 16）。

Thomas Wang 32 位哈希每一步（`x += ~(x<<15)`、`x ^= x>>10`……）都是可逆的，整体是**双射**，
所以不同的 32 位整数不会相互碰撞（截取低位后的桶冲突仍然会有）。

## 5. 双重哈希

冲突时的探测步长 `step = DoubleHash(h) | 1`。奇数步长与 2 的幂容量互质，探测序列能遍历所有桶
（测试 `DoubleHashProbeVisitsWholeTable` 验证）。不同键的步长不同，避免线性探测的"主聚集"。

## 6. HashInts 的一个坑

最初照搬 32 位随机常数：`(k1*a + k2*b) >> 32`。当 a、b 是 1、2 这样的小数时，乘积不足 2^32，
结果恒为 0——`HashInts(1,2) == HashInts(2,1) == 0`。Blink 的调用者总是先对两个分量做哈希，
所以不会出问题，但这是个隐藏前提。本项目改用 64 位奇数常数，单元测试也覆盖了这个情况。

## 7. StringHasher

- **按 UChar 计算**：Latin-1 的 `"héllo"`（8 位存储）和 UTF-16 的 `u"héllo"` 哈希相同。
  这是 StringImpl 8/16 位双存储能共存于同一张 AtomicString 表的前提。
- **高 8 位清零**：StringImpl 把哈希与 8 个标志位放进同一个 32 位字段。
- **永不为 0**：0 表示"尚未计算"，以便惰性缓存。
- **可增量**：`AddCharacter` 维护一个"悬挂字符"，奇数个字符也能正确成对处理。
- **Converter**：传入大小写折叠转换器就得到大小写不敏感的哈希（HTML 属性名等场景）。

## 8. 测试中的编译器告警

GCC Release 下 `EXPECT_FALSE(IsDeletedValue(p))` 会引发 `-Wfree-nonheap-object`：
在"断言失败"分支里 `p.get() == (int*)-1`，随后 `p` 析构 delete 了 -1。
这是路径敏感分析的误报。测试改为只在不持有资源的对象上检查墓碑判断。

## 测试

`tests/hash_traits_test.cc`：整数哈希无碰撞、步长整数/对齐指针的低位分布、整数宽度处理、
HashInts 区分顺序且碰撞极少、双重哈希遍历全表、StringHasher 的 8/16 位一致性、增量与批量一致、
高 8 位清零且非零、大小写折叠转换器，以及各类 HashTraits 的空值/墓碑/相等/哈希语义。
