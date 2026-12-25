# Step 05：容器层——VectorTraits 与 Vector

> tag: `step-05-vector`

## 本步新增

| 文件 | 作用 | 对应 Chromium |
| --- | --- | --- |
| `wtf/wtf_size_t.h` | 32 位大小类型 `wtf_size_t`、`kNotFound` | `wtf/wtf_size_t.h` |
| `wtf/vector_traits.h` | `VectorTraits<T>`、`SimpleClassVectorTraits` | `wtf/vector_traits.h` |
| `wtf/vector.h` | `VectorTypeOperations`、`VectorBuffer`、`Vector<T, inlineCapacity>` | `wtf/vector.h` |

## 1. 三层结构

```
Vector<T, N>                 元素语义：push_back/insert/EraseAt/拷贝/移动/扩容策略
  └─ VectorBuffer<T, N>      存储管理：内联缓冲区 / 堆缓冲区、分配、释放
       └─ VectorInlineStorage<T, N>   alignas(T) char[N * sizeof(T)]（N=0 时为空类，EBO 不占空间）
VectorTypeOperations<T>      元素批量操作：按 VectorTraits 选择 memcpy/memset 或逐个构造
```

## 2. VectorTraits：把"类型知识"变成编译期常量

| 字段 | `int` | `scoped_refptr<T>` | `std::string` |
| --- | --- | --- | --- |
| kNeedsDestruction | ✗ | ✓ | ✓ |
| kCanInitializeWithMemset | ✓ | ✓（全 0 = 空指针） | ✗ |
| kCanMoveWithMemcpy | ✓ | ✓（**可重定位**） | ✗（SSO 有自指指针） |
| kCanCompareWithMemcmp | ✓ | ✓ | ✗ |

**可重定位（relocatable）** 是这里最重要的概念：`scoped_refptr` 的移动构造 + 析构旧对象，
效果与"把 8 个字节 memcpy 过去然后忘掉旧位置"完全一样。于是 `Vector<scoped_refptr<T>>`
扩容时既不用逐个移动，也不用逐个析构；如果已经在堆上，还可以直接调用分配器的
`Realloc`，**同一 slot 能装下时零拷贝**。C++ 标准直到 C++26 才提出
`trivially relocatable`，WTF 很早就用 traits 手工声明了。

所有选择都是 `if constexpr`：

```cpp
static void Move(T* src, T* src_end, T* dst) {
  if constexpr (Traits::kCanMoveWithMemcpy)
    memcpy(dst, src, bytes);
  else
    for (...) { new (dst) T(std::move(*src)); src->~T(); }
}
```

## 3. 内联容量

```cpp
Vector<Attribute, 8> attrs;   // 前 8 个元素存放在对象内部，0 次堆分配
```

- `buffer_` 指向内联缓冲区或堆缓冲区；`HasOutOfLineBuffer()` 区分二者。
- 移动构造：对方在堆上就偷指针（O(1)）；在内联缓冲区里就只能逐个搬元素。
- `swap`：双方都在堆上时交换指针；否则退化为三次移动。
- `shrink_to_fit`：元素数降到 N 以下时搬回内联缓冲区并释放堆内存。

## 4. 扩容策略与"白拿"分配器零头

```cpp
new_capacity = max(需要的大小, max(4, old + old/4 + 1));   // 至少增长 25%
actual_bytes = Partitions::BufferPotentialCapacity(new_capacity * sizeof(T));
capacity_    = actual_bytes / sizeof(T);                      // 把整个 slot 都当作容量
```

例如 `reserve(100)` 的 `Vector<int>` 需要 400 字节，PartitionAlloc 实际给 448 字节的 slot，
于是容量是 112 而不是 100。25% 的增长率比 std::vector 常见的 1.5x/2x 更省内存，
而利用零头又降低了实际的搬迁次数。

## 5. 别名陷阱：`v.push_back(v[0])`

参数是对旧缓冲区元素的引用，扩容后旧缓冲区被释放，引用悬空。WTF 的处理：

```cpp
auto* ptr = &value;
ptr = ExpandCapacity(size() + 1, ptr);   // 若 ptr 在旧缓冲区内，换算到新缓冲区的同一偏移
new (end()) T(std::forward<U>(*ptr));
```

`insert` 中被插入的值若来自自身，会被元素平移改变，所以先拷贝一份；`Append` 同样修正指针。

## 6. 安全性

- `operator[]` / `at()` 都 `CHECK` 边界（Blink 在 2019 年左右把它从 DCHECK 升级为 CHECK）。
- 所有 `size * sizeof(T)` 计算使用 `CheckedNumeric`；容量上限为 `UINT32_MAX / 2 / sizeof(T)`。
- 后备存储来自 **Buffer 分区**，与普通对象隔离。

## 测试

`tests/vector_test.cc`：头部大小为 16 字节、容量利用 slot 零头、25% 增长率、内联容量零堆分配
与 `shrink_to_fit` 回到内联、非平凡类型无泄漏/无重复析构、含自指指针的类型通过移动构造搬迁、
`push_back(v[0])`/`insert(1, v.back())`/`AppendVector(v)` 别名安全、越界 CHECK、
内联缓冲区下的 swap/移动、`scoped_refptr` 元素扩容不影响计数且 resize 后为空指针。
