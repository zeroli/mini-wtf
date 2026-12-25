# Step 08：开放寻址 HashTable 与 HashSet

> tag: `step-08-hash-table`

## 本步新增

| 文件 | 作用 | 对应 Chromium |
| --- | --- | --- |
| `wtf/hash_table.h` | `HashTable`、迭代器、`IdentityHashTranslator`、`IdentityExtractor` | `wtf/hash_table.h` |
| `wtf/hash_set.h` | `HashSet<T, Traits>` | `wtf/hash_set.h` |

## 1. 为什么是开放寻址

```
std::unordered_set<int>（链式）          WTF::HashSet<int>（开放寻址）
桶数组 → 链表节点（每个元素一次 malloc）    一整块数组，桶里直接是值
查找：hash → 桶 → 指针跳转 → 比较          查找：hash → 桶 → 比较（同一 cache line 附近）
每元素开销：节点头 + next 指针 + 哈希缓存   每元素开销：装载因子带来的空桶
```

Blink 的 DOM、样式、布局里到处是"指针 → 某物"的小表；开放寻址省掉了大量小分配，
遍历和查找也更 cache 友好。代价是：不能存特殊值（Step 07）、迭代器/引用在插入后失效。

## 2. 核心参数

| 参数 | 值 | 说明 |
| --- | --- | --- |
| 容量 | 2 的幂，最小 8 | 下标 `h & (size-1)` |
| 探测 | 双重哈希 `step = DoubleHash(h) \| 1` | 奇数步长遍历全表 |
| 扩容 | `(元素 + 墓碑) * 2 >= 容量` | 最大装载因子 1/2 |
| 原地重哈希 | 扩容时若 `元素 * 6 < 容量 * 2` | 墓碑太多，清理即可 |
| 缩容 | `元素 * 6 < 容量` 且容量 > 8 | 最小装载因子 1/6 |

装载因子上限 1/2 看似浪费，但开放寻址的探测长度随装载因子急剧上升
（线性探测在 α=0.9 时平均失败探测 ~50 次），WTF 选择用空间换稳定的查找速度。

## 3. 查找、插入、删除

```cpp
// 查找
while (true) {
  entry = table_ + i;
  if (IsEmptyBucket(*entry)) return nullptr;              // 空桶：一定不存在
  if (!IsDeletedBucket(*entry) && Equal(Extract(*entry), key)) return entry;
  if (!probe) probe = DoubleHash(h) | 1;                  // 第一次冲突才计算步长
  i = (i + probe) & size_mask;
}
```

- **插入**：探测时记住遇到的第一个墓碑；直到遇到空桶才能确认键不存在，然后优先复用墓碑。
  复用前要先 `InitializeBucket`，因为墓碑不是合法对象。
- **删除**：析构元素，原地构造墓碑，`deleted_count_++`。元素不搬动，所以删除很便宜。
- **墓碑的代价**：查找必须跳过它们，所以扩容判断把墓碑也计入装载因子。
  测试 `ChurnRehashesInPlace` 模拟"元素数恒定 ~20、不停插新删旧"：
  墓碑不断累积，触发的是原地重哈希而不是无限扩容，容量始终不超过 128。

## 4. 重哈希的两条路径

```cpp
if constexpr (VectorTraits<ValueType>::kCanMoveWithMemcpy)
  memcpy(dst, &bucket, sizeof(ValueType));        // int、指针、scoped_refptr、unique_ptr……
else {
  dst->~ValueType();  new (dst) ValueType(std::move(bucket));
}
```

可重定位类型按位搬运，旧表直接释放，**不调用任何析构函数**（约定：可重定位类型的空值不持有资源）。
新表若 `kEmptyValueIsZero`，一次 `memset` 完成初始化。

## 5. 模板参数的拆分

```cpp
HashTable<Key, Value, Extractor, Traits, KeyTraits>
HashSet<T>       = HashTable<T, T,               IdentityExtractor,  HashTraits<T>, HashTraits<T>>
HashMap<K, V>    = HashTable<K, KeyValuePair<K,V>, KeyValuePairExtractor, ...>   // step 09
```

所有查找/插入都以 **Translator** 为模板参数：`GetHash(key)`、`Equal(stored, key)`、
`Translate(bucket, key, extra)`。默认的 `IdentityHashTranslator` 直接转给 `KeyTraits`；
step 09 会用自定义 Translator 实现"用 `const char*` 在 `HashSet<String>` 中查找"之类的异构查找。

## 6. Debug 下的安全网

- **特殊值作为键**：`CheckKey` 在 DCHECK 版本中检查 `key != 空值 && key != 墓碑`。
  `HashSet<int>::insert(0)` 若不检查，元素会写进一个"看起来是空"的桶，计数+1 却永远找不到。
- **迭代器失效**：表维护 `modifications_` 计数，迭代器创建时记下，解引用/递增时比对。
  插入可能触发重哈希、旧表被释放，此时继续使用迭代器就是 use-after-free。

## 7. 与 Blink 的差异

- Blink 的 `HashTable` 还要支持 Oilpan（GC）：弱引用处理、增量标记期间的写屏障、
  "迭代中禁止 GC"等，本项目全部省略。
- Blink 有 `HashTableStats`（探测次数统计）与 `queue_flag_` 位，这里省略。

## 测试

`tests/hash_set_test.cc`：基本增删查与 AddResult、装载因子始终 < 1/2 且容量为 2 的幂、
删除留墓碑与复用墓碑、缩容清空墓碑、高频增删下原地重哈希、与 `std::unordered_set` 5 万步随机对拍、
`IntWithZeroKeyHashTraits`、`scoped_refptr` 裸指针查找不改计数与 `Take`、`unique_ptr` 所有权与缩容搬运、
不可 memcpy 的自定义类（拷贝/移动/相等）、初始化列表与 swap、`ReserveCapacityForSize`，
以及 Debug 下特殊键与迭代器失效的 DCHECK。
