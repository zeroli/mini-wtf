# Step 16：OnceCallback / RepeatingCallback 与 BindOnce / BindRepeating

> tag: `step-16-functional`

## 本步新增 / 修改

| 文件 | 作用 | 对应 Chromium |
| --- | --- | --- |
| `wtf/functional.h` | 回调类型、Bind、生命周期包装器 | `base/functional/{callback,bind,bind_internal}.h`、`wtf/functional.h` |
| `wtf/weak_ptr.h` | `WeakPtr::MaybeValid()` 改为读取原子失效标志（见第 7 节） | `base/memory/weak_ptr.h` |
| `tests/functional_test.cc` | 单元测试 | `bind_unittest.cc` / `callback_unittest.cc` |

## 1. 为什么不用 std::function

浏览器中回调无处不在：任务投递、IPC 应答、定时器、网络加载完成通知……而且**大多是异步的**——回调运行时，
发起它的对象可能早已销毁。`std::function` + lambda 捕获 `this` 是最常见的 UAF（释放后使用）来源之一。
Chromium 的回调系统把两件事写进了类型系统：

| 问题 | std::function | Chromium / WTF |
| --- | --- | --- |
| 运行几次？ | 不表达 | `OnceCallback`（一次，move-only） vs `RepeatingCallback` |
| 绑定参数的所有权？ | 捕获时隐式决定 | Once 运行时 **move** 给目标；Repeating 以 const& 传递 |
| `this` 的生命周期？ | 不表达 | **必须**显式写 `Unretained` / `WeakPtr` / `RetainedRef` / `Owned`，否则编译失败 |
| 对象已销毁怎么办？ | UAF | 绑定到 `WeakPtr` 的方法自动跳过 |
| 拷贝代价 | 可能深拷贝捕获的对象 | 只加一次原子引用计数 |
| 对象大小 | 通常 32~64 字节（含小对象缓冲） | **一个指针** |

## 2. 用法速览

```cpp
int Add(int a, int b);

OnceCallback<int(int)> add5 = BindOnce(&Add, 5);      // 部分应用：绑定第一个参数
int r = std::move(add5).Run(3);                        // 8；之后 add5.is_null() == true

RepeatingCallback<void()> tick = BindRepeating(&Timer::Fire, weak_factory_.GetWeakPtr());
tick.Run();                                            // Timer 已销毁时什么也不做

auto cb = BindOnce(&Consume, std::make_unique<Foo>()); // 绑定 move-only 参数
auto chain = BindOnce(&Parse).Then(BindOnce(&Render)); // 链式组合
```

回调的签名由编译器推导：**目标函数签名去掉已绑定的前 N 个参数**。`Sum3(int,int,int)` 绑定 1 个参数，
得到 `RepeatingCallback<int(int,int)>`。

## 3. 内部结构

```
OnceCallback<R(A...)> / RepeatingCallback<R(A...)>     sizeof == sizeof(void*)
   └── scoped_refptr<BindStateBase>
          ┌──────────────── BindStateBase ────────────────┐
          │ atomic ref_count                              │  ThreadSafeRefCounted
          │ void (*polymorphic_invoke_)()   ← Invoker::Run / RunOnce
          │ void (*destructor_)(const BindStateBase*)     │  ← BindState::Destroy
          │ bool (*is_cancelled_)(...) / maybe_valid_(...) │
          ├──────────── BindState<F, Bound...> ───────────┤
          │ F functor_                                    │
          │ std::tuple<Bound...> bound_args_              │
          └───────────────────────────────────────────────┘   ← 一次 FastMalloc 分配
```

### 3.1 没有虚函数的类型擦除

`BindStateBase` 不需要知道 `F` 和 `Bound...`，但必须能"运行"和"销毁"自己。常规做法是虚函数，
Chromium 选择**在构造时存入普通函数指针**：

- `destructor_` 指向模板静态函数 `BindState<F, Bound...>::Destroy`，它 `delete static_cast<const BindState*>(self)`。
  引用计数归零时，自定义的 `BindStateBaseRefCountTraits::Destruct` 调用它（Step 04 中 RefCounted 的 Traits 扩展点在此派上用场）。
- `polymorphic_invoke_` 指向 `Invoker<BindState, R(Unbound...)>::Run` 或 `RunOnce`。

好处：省去 vptr；更重要的是 **invoke 函数指针直接携带真实签名** `R(*)(BindStateBase*, PassingType<Unbound>...)`，
不需要把参数打包成 `void*`。它以 `void(*)()` 存储（C++ 保证函数指针间 `reinterpret_cast` 往返是安全的），
在 `Callback<R(A...)>::Run` 中再转换回来——此时回调类型本身就知道签名。

### 3.2 一次运行 vs 多次运行：区别在 Invoker，而不在回调对象

```cpp
static R RunOnce(BindStateBase* base, ...) {   // BindOnce 存这个
  return RunImpl(std::move(storage->functor_), std::move(storage->bound_args_), ...);
}
static R Run(BindStateBase* base, ...) {       // BindRepeating 存这个
  return RunImpl(storage->functor_, storage->bound_args_, ...);  // const 左值
}
```

`BindImpl` 用 `if constexpr` **只实例化需要的那一个**——如果两者都被实例化，`Run` 中对 `unique_ptr` 绑定参数的拷贝会编译失败。
`RepeatingCallback` 隐式转换为 `OnceCallback` 时，共享的 BindState 里存的仍是 `Run`，因此转换后运行也不会把参数 move 走，
其他 Repeating 副本仍可正常使用。

### 3.3 `Run() &&`

```cpp
R Run(Args... args) && {
  OnceCallback callback = std::move(*this);   // 先把自己掏空
  ...invoke(callback.bind_state_.get(), args...);
}                                              // callback 析构 → BindState 随即释放
```

- 只有右值才能 `Run`：`cb.Run()` 命中另一个带 `static_assert` 的 `const&` 重载，给出可读的中文错误。
- 运行后回调为空，绑定参数在 `Run` 返回前就被释放——"一次性"在运行期也成立。
- `RepeatingCallback::Run` 先拷贝一份 `scoped_refptr` 再运行：回调执行中把持有自己的成员 `Reset()` 掉也是安全的（测试 `CallbackSurvivesSelfReset`）。

### 3.4 参数传递：`PassingType<T>`

`Run(Args...)` → `invoke(base, PassingType<Args>...)` → 目标函数。`PassingType<T>` 对标量按值、对其他类型按 `T&&`，
保证一个按值传入的 `String` / `unique_ptr` 在整条链路上**只被移动，不被拷贝**。

### 3.5 解包（Unwrap）

绑定参数存储的是包装器，运行时由 `BindUnwrapTraits<T>::Unwrap` 还原：

| 绑定写法 | BindState 中存储 | 传给目标函数 | 生命周期 |
| --- | --- | --- | --- |
| `Unretained(p)` | `UnretainedWrapper<T>` | `T*` | 不管理，调用者保证 |
| `RetainedRef(p)` | `RetainedRefWrapper<T>`（内含 scoped_refptr） | `T*` | 回调持有一个引用 |
| `Owned(p)` | `OwnedWrapper<T>`（内含 unique_ptr） | `T*` | 回调销毁时 delete |
| `weak_ptr` | `WeakPtr<T>` | 通过 `operator*` 调用 | 失效则跳过调用 |
| `scoped_refptr<T>` | `scoped_refptr<T>` | 通过 `operator*` 调用 | 回调持有一个引用 |

## 4. 编译期安全检查

`BindImpl` 中的 `static_assert`（消息均为中文）：

| 规则 | 原因 |
| --- | --- |
| 成员函数的接收者不能是裸指针 | 强迫在绑定处写明生命周期：`Unretained(this)` 一眼可见风险 |
| 不能绑定指向引用计数对象的裸指针 | 应当 `RetainedRef`，否则回调运行时对象可能已释放 |
| 绑定到 `WeakPtr` 的方法必须返回 `void` | 对象销毁后调用被跳过，无法产生返回值 |
| 不允许有捕获的 lambda / 有状态函数对象 | 捕获隐藏了生命周期；状态应作为绑定参数显式传入 |
| 绑定参数不能对应非 const 左值引用形参 | 修改的是 BindState 中的副本，调用方看不到，几乎总是 bug |
| `BindRepeating` 不能绑定 `OnceCallback` | 一次性的东西不能被多次运行 |
| 对左值 `OnceCallback` 调用 `Run()` | 必须 `std::move(cb).Run()`，让"用完即空"在代码中可见 |

这些检查在开发时都用 `g++ -fsyntax-only` 编写反例逐一验证过会触发。

## 5. 取消：IsCancelled / MaybeValid

```cpp
auto cb = BindRepeating(&Counter::IncrementBy, counter->GetWeakPtr());
counter.reset();
cb.IsCancelled();   // true：运行它不会有任何效果
```

任务队列可以借此**丢弃已取消的任务**而不必运行它们。`BindState` 在编译期判断"成员函数 + 第一个绑定参数是 WeakPtr"，
只有这种情况才生成真正检查 WeakPtr 的 `is_cancelled_` 函数，其余回调的取消查询恒为 `false`，零开销。

- `IsCancelled()`：必须在 WeakPtr 绑定的线程上调用（会做线程检查）。
- `MaybeValid()`：可在任意线程调用；返回 `false` 时一定已取消，返回 `true` 时可能下一刻被取消。跨线程任务调度器用它做快速过滤。

## 6. Then：组合

```cpp
OnceCallback<String(int)> chain = BindOnce(&Add, 1).Then(BindOnce(&Format));
```

`Then` 本身就是用 Bind 实现的：把两个回调作为绑定参数交给一个静态辅助函数 `ThenHelper`，
它先运行第一个回调，再把返回值交给第二个（第一个返回 `void` 时，第二个不接收参数）。这也展示了"回调可以作为绑定参数"。

## 7. 对 Step 04 WeakPtr 的修正

原先 `WeakPtr::MaybeValid()` 只判断 flag 指针非空，对象销毁后仍返回 `true`，无法起到过滤作用。
现在 `WeakReferenceFlag::is_valid_` 改为 `std::atomic<bool>`，`MaybeValid()` 以 relaxed 方式读取：

- 原子化只是为了让**跨线程读取**不构成数据竞争；
- "检查有效 → 使用对象"仍然必须在绑定线程上完成（`IsValid()` 保留线程检查）。

这与 Chromium `WeakReference::Flag` 的做法一致。

## 8. 与 Chromium 的差异

- 省略了 `base::Passed`、`std::ref` 支持、`IgnoreResult`、`BindPostTask`、`SplitOnceCallback`、`raw_ptr` 悬垂检测等。
- Blink 的 `CrossThreadBindOnce` 还会用 `CrossThreadCopier` 在编译期检查每个绑定参数能否安全跨线程（如 `String` 必须 `IsolatedCopy()`），此处未实现。
- Chromium 允许非引用计数类型的裸指针接收者（逐步迁移到 `raw_ptr`），本项目更严格：所有裸指针接收者都必须写 `Unretained`。

## 9. 测试要点

- 回调对象只有一个指针大小；`Run` 后 OnceCallback 为空。
- 一次 Bind 恰好一次 FastMalloc 分配；拷贝 RepeatingCallback 不分配；Once 运行完立即释放。
- move-only 参数（绑定的和未绑定的）；Repeating 运行不消耗绑定参数。
- `Unretained` / `RetainedRef` / `scoped_refptr` / `Owned` 的生命周期（引用计数对象在回调 Reset 后才析构；Owned 在最后一个副本销毁时 delete）。
- WeakPtr 接收者销毁后 `IsCancelled()`、`MaybeValid()` 与跳过调用。
- Repeating → Once 转换、回调作为 functor 再绑定、`Then` 链（含 void 返回）。
- 回调运行中 Reset 自身；4 线程并发拷贝/运行同一回调。
