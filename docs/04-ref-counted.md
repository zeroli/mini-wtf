# Step 04：对象层——引用计数与弱引用

> tag: `step-04-ref-counted`

## 本步新增

| 文件 | 作用 | 对应 Chromium |
| --- | --- | --- |
| `wtf/ref_counted.h` | `RefCounted<T>`、`ThreadSafeRefCounted<T>`、`scoped_refptr<T>`、`AdoptRef`、`MakeRefCounted` | `base/memory/ref_counted.h`、`scoped_refptr.h` |
| `wtf/weak_ptr.h` | `WeakPtr<T>`、`WeakPtrFactory<T>` | `base/memory/weak_ptr.h` |

## 1. 侵入式引用计数 vs std::shared_ptr

| | `std::shared_ptr<T>` | `scoped_refptr<T>` |
| --- | --- | --- |
| 指针大小 | 2 个字（对象 + 控制块） | **1 个字** |
| 计数位置 | 独立控制块（`make_shared` 可合并） | **对象内部** |
| 计数操作 | 总是原子操作 | `RefCounted` 用普通 `++`；仅 `ThreadSafeRefCounted` 用原子 |
| 从裸指针恢复 | 危险（会产生第二个控制块） | 安全（计数就在对象里） |

Blink 绝大多数引用计数对象只在一个线程上使用，非原子计数可以省下大量
`lock xadd` 指令。`StringImpl`（step 12）就是这样一个高频对象。

## 2. CRTP 与非模板基类

```cpp
class RefCountedBase { uint32_t ref_count_; bool Release(); ... };  // 非模板，代码只有一份
template <typename T, typename Traits>
class RefCounted : public RefCountedBase {
  void Release() const {
    if (RefCountedBase::Release())
      Traits::Destruct(static_cast<const T*>(this));  // 以真实类型 delete
  }
};
```

- 计数逻辑放在非模板基类里，避免每个 T 都实例化一份——这是控制**模板代码膨胀**的
  常用手法。
- 通过 CRTP 拿到真实类型 `T`，即使 T 没有虚析构函数也能正确 `delete`。
- `Traits` 可定制销毁方式（例如 Blink 中某些对象回到对象池，或投递到另一个线程析构）。

## 3. Adoption（领养）规则

对象 `new` 出来时计数已经是 **1**，必须立刻 `AdoptRef()`，它不会再 +1：

```cpp
scoped_refptr<Foo> foo = WTF::MakeRefCounted<Foo>(args);  // = AdoptRef(new Foo(args))
```

如果计数从 0 开始，那么"构造函数里把 `this` 交给某个 scoped_refptr，随后那个临时
scoped_refptr 析构"就会把计数从 1 减到 0，对象在构造期间被删掉。从 1 开始彻底消除了
这一窗口。DCHECK 构建中 `needs_adoption_` 标记会捕获"未领养就被引用"的错误用法。

## 4. 原子计数的内存序

```cpp
void AddRef()  { ref_count_.fetch_add(1, std::memory_order_relaxed); }
bool Release() { return ref_count_.fetch_sub(1, std::memory_order_acq_rel) == 1; }
```

- `AddRef` 用 relaxed：调用者手上已经有一个引用，对象不会在此刻被删，无需同步。
- `Release` 用 acq_rel：release 保证"我对对象的写"发生在计数减少之前；
  acquire 保证最后一个线程在析构前能看到所有其他线程的写。
  （`std::shared_ptr` 的主流实现也是这样做的。）

## 5. WeakPtr

```
 WeakPtrFactory ──持有──► Flag(refcounted, is_valid) ◄──持有── WeakPtr ×N
        │ 析构 / InvalidateWeakPtrs
        └──► flag.is_valid = false
```

- Flag 本身由引用计数管理，所以对象销毁后，WeakPtr 读取 Flag 依然安全。
- `WeakPtrFactory` 应该是类的**最后一个成员**：成员按声明逆序析构，它最先析构，
  使其他成员析构过程中不会再有人通过 WeakPtr 访问到半析构的对象。
- 解引用失效的 WeakPtr 使用 `CHECK` 而不是 `DCHECK`——这属于"不成立就是安全漏洞"。

> **勘误（Step 16）**：最初的 `MaybeValid()` 只判断 flag 指针非空，对象销毁后仍返回 true。
> Step 16 将 `is_valid` 改为 `std::atomic<bool>`，`MaybeValid()` 跨线程读取该标志，详见 [16-functional.md](16-functional.md) 第 7 节。

## 测试

`tests/ref_counted_test.cc`：拷贝/移动对计数的影响、自赋值、`release()` 后手动释放、
通过基类指针析构、未领养即引用触发 DCHECK、4 线程并发增减计数、
WeakPtr 在对象析构和显式失效后为空且解引用触发 CHECK。
