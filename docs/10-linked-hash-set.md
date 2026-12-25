# Step 10：LinkedHashSet 与 VectorBackedLinkedList

> tag: `step-10-linked-hash-set`

## 本步新增

| 文件 | 作用 | 对应 Chromium |
| --- | --- | --- |
| `wtf/linked_hash_set.h` | `VectorBackedLinkedList<T>`、`LinkedHashSet<T>` | `wtf/vector_backed_linked_list.h`、`wtf/linked_hash_set.h` |
| `wtf/vector.h`（修改） | `MoveFrom` 在内联容量为 0 时用 `if constexpr` 剪掉内联搬移路径 | — |

## 1. 需求：既要 O(1) 查找，又要稳定顺序

`HashSet` 的遍历顺序由哈希值决定，且每次 rehash 都会变。Blink 里很多地方需要
"去重 + 按插入顺序遍历"，例如：待执行的回调队列、样式表列表、LRU 缓存。
`LinkedHashSet` 就是为此而生。

## 2. 两代实现

**旧版 Blink（~2020 前）**：把 `prev/next` 指针直接放进 HashTable 的桶里。

```
桶: [value | prev* | next*]   ← rehash 移动桶后，所有指向它的指针都要修补
```

问题：rehash 要逐个修复邻居指针、实现复杂；与 Oilpan GC 的 backing store 搬迁难以兼容。

**新版 Blink（本项目采用）**：

```
HashMap<T, wtf_size_t>              VectorBackedLinkedList<T>（一个 Vector<Node>）
  "b" → 2                           下标: 0(哨兵)   1       2       3
  "a" → 1                           prev:  3        0       1       2
  "c" → 3                           next:  1        2       3       0
                                    value: -        "a"     "b"     "c"
```

- 节点之间用**下标**相连；Vector 扩容搬家后下标不变，无需修补；
- 下标 0 是哨兵：`anchor.next` 是头、`anchor.prev` 是尾，循环链表让插入/删除无需判空；
- HashMap 只存"值 → 下标"，rehash 时只搬一个 `wtf_size_t`，与链表完全解耦。

## 3. 空闲链表

删除节点时不从 Vector 中真正移除（那会让后续下标全部错位），而是：

1. 把它从双向链表摘下；
2. 把值重置为 `Traits::EmptyValue()`——**立即**释放资源（`scoped_refptr` 引用计数立刻减一）；
3. 用 `next` 字段把它挂到空闲链表头 `free_head_`。

下次插入优先复用空闲节点。测试 `FreedNodesAreReused` 验证反复增删后节点总数不变。

## 4. API

| API | 不存在时 | 已存在时 |
| --- | --- | --- |
| `insert(v)` | 追加到尾 | 不动 |
| `AppendOrMoveToLast(v)` | 追加到尾 | **挪到尾** |
| `PrependOrMoveToFirst(v)` | 插到头 | **挪到头** |
| `InsertBefore(it / value, v)` | 插到指定位置前 | 不动 |
| `erase(v / it)`、`RemoveFirst()`、`pop_back()` | — | 删除 |
| `front()`、`back()`、`begin/end`、`rbegin/rend` | — | — |

"挪动"只是改 4 个下标，O(1)。用 `AppendOrMoveToLast` + `RemoveFirst` 就能写出一个 LRU：

```cpp
lru.AppendOrMoveToLast(key);      // 访问即变为最新
if (lru.size() > kCapacity)
  lru.RemoveFirst();              // 淘汰最久未用
```

插入路径只做一次哈希查找：先用 `map_.insert(value, 0)` 判重并占位，
若是新键再插入链表，然后把真实下标回填到 `result.stored_value->value`。

## 5. 迭代器

迭代器 = `(链表指针, 节点下标)`，是双向迭代器，因此可以直接用 `std::reverse_iterator`。

与 `HashSet` 迭代器的关键区别：**插入不会使它失效**（下标稳定）。只有删除它指向的
元素才会。测试 `IteratorSurvivesInsertions` 在插入近千个元素、多次扩容后，旧迭代器仍可用。

## 6. 一个类型细节：erase(iterator)

`LinkedHashSet<scoped_refptr<Node>>` 的 `PeekInType` 是 `const Node*`，而 `*it` 的类型是
`scoped_refptr<Node>`，不能隐式转换为裸指针。所以 `erase(iterator)` 内部改用一个
接受任意类型的翻译器 `ValueLookup`（直接调用 `Traits::GetHash/Equal`）在 HashMap 中查找
——这正是 Step 09 介绍的 HashTranslator 的又一个用途。

另外，删除时先删 HashMap 条目、**最后**才删链表节点，因为参数 `value` 可能正引用着那个链表节点。

## 7. 代价

- 每个值存两份（HashMap 的键 + 链表节点），因此 T 必须可拷贝；`scoped_refptr` 会持有两个引用；
  `unique_ptr` 不支持（Blink 同样如此）。
- 额外的每元素开销：两个 `wtf_size_t` 下标 + HashMap 中的一个下标。

## 8. 顺手修复：Vector::MoveFrom 的 -Wnonnull 误报

`std::swap(Vector<Node>, ...)` 在 Release 下内联后，GCC 认为"对方用内联缓冲区"分支可能
以空指针调用 `memcpy`。但内联容量为 0 时该分支只会遇到空 Vector，于是用
`else if constexpr (c > 0)` 在编译期剪掉。这与 Step 06 Deque 中的修复思路一致。

## 9. 测试（`tests/linked_hash_set_test.cc`）

- 链表底层：头尾、MoveBefore、空闲节点复用；
- 插入顺序、重复插入不移动、反向迭代；
- `AppendOrMoveToLast` / `PrependOrMoveToFirst` / `InsertBefore`；
- 与 `std::list + std::unordered_map` 参照模型随机对拍 20000 步；
- `scoped_refptr` 值在删除时立即释放；拷贝与 swap；
- DCHECK：空集合上调用 `front()` / `RemoveFirst()`。
