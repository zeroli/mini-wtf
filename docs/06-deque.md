# Step 06：容器层——环形缓冲区 Deque

> tag: `step-06-deque`

## 本步新增

| 文件 | 作用 | 对应 Chromium |
| --- | --- | --- |
| `wtf/deque.h` | `Deque<T, inlineCapacity>` 双端队列 | `wtf/deque.h` |

## 1. 为什么不用 std::deque

libstdc++ 的 `std::deque` 是"中控 map + 若干 512 字节的块"：

- 即使只存 1 个元素，也要分配 map（8 个指针）和一个块，共 2 次分配、约 600 字节；
- 迭代器有 4 个指针，`++` 要判断是否跨块；
- 好处是 `push_front/push_back` 不会使元素引用失效。

Blink 里 Deque 主要用作**任务队列、BFS 队列、历史记录缓冲**，元素少、进出频繁，
几乎不依赖引用稳定性。于是 WTF 选择一块连续的环形缓冲区：

```
未绕回：[ . . . 3 4 5 . . ]   start_=3, size_=3
绕回：  [ 7 8 . . . . 5 6 ]   start_=6, size_=4
```

## 2. 复用 Vector 的零件

```cpp
template <typename T, wtf_size_t inlineCapacity = 0>
class Deque : private VectorBuffer<T, inlineCapacity> { ... wtf_size_t start_; };
```

- **VectorBuffer**：分配/释放、内联存储、按 slot 实际大小确定容量；
- **VectorTypeOperations**：析构、重定位、拷贝都按 VectorTraits 自动选 memcpy 或逐个构造。

所以 `Deque<int>` 只有 24 字节，`Deque<Task, 8>` 前 8 个元素零分配。

## 3. 下标换算：不用取模

容量来自 slot 大小，**不一定是 2 的幂**，不能用 `& (cap-1)`。
又因为 `start_ < cap` 且 `i < cap`，`start_ + i < 2*cap`，一次比较就够了：

```cpp
wtf_size_t Wrap(wtf_size_t index) const {
  return index >= capacity_ ? index - capacity_ : index;
}
```

`push_front` 时 `start_` 往回走：`start_ == 0 ? capacity_ - 1 : start_ - 1`。

## 4. 扩容：把两段"拉直"

元素最多分成两段连续区间 `[start_, 尾)` 和 `[0, 绕回部分)`。`ForEachSegment`
把这个事实封装起来，析构、拷贝、扩容都只需对每段调用一次 VectorTypeOperations：

```cpp
ForEachSegment(old_buffer, start_, size_, old_capacity, [&dst](T* b, T* e) {
  TypeOperations::Move(b, e, dst);   // int / scoped_refptr 这里就是一次 memcpy
  dst += e - b;
});
start_ = 0;
```

增长策略与 Vector 一致：`max(16, old + old/4 + 1)`。

## 5. 与 Blink 实现的差异

Blink 用 `start_/end_` 两个下标，并**永远空出一个槽**以区分"空"与"满"
（`start_ == end_` 为空）。本项目用 `start_/size_`，能用满全部容量，
取尾部位置时多一次加法。两者都是经典环形队列写法。

## 6. 别名安全与检查

- `d.push_back(d.front())` 在满容量时会扩容，参数引用将悬空。
  做法是：满了就先构造临时对象，再扩容、再移动进去。
- `operator[]` / `pop_front` / `pop_back` 对越界、空队列都会 `CHECK`。
- 迭代器保存"容器指针 + 逻辑下标"，是随机访问迭代器，可直接用于 `std::sort`。

## 7. 一个编译器告警的教训

无内联容量时，"不在堆上"等价于"为空"。如果移动构造里仍然走"逐个搬内联元素"的分支，
GCC 在 Release 下会把 `memcpy(dst, nullptr, n)` 视作可能发生（-Wnonnull）。
用 `if constexpr (inlineCapacity == 0) return;` 把这条不可达路径在编译期删掉，
既消除告警也让意图更清楚。Vector 的 `reserve` 用同样思路处理空缓冲区。

## 测试

`tests/deque_test.cc`：两端进出、FIFO 反复绕圈容量不变、绕回状态下扩容被拉直、
与 `std::deque` 的 2 万步随机对拍、非平凡类型无泄漏、不可 memcpy 类型、内联容量与移动、
移动时偷堆缓冲区、内联与堆的 swap、满容量下的别名 push、迭代器与 `std::sort`、
`scoped_refptr` 元素计数、越界/空队列 CHECK。
