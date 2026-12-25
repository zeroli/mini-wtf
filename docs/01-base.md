# Step 01：基础层——编译器宏、断言、数学工具与溢出检查

> tag: `step-01-base`

## 本步新增

| 文件 | 作用 | 对应 Chromium |
| --- | --- | --- |
| `wtf/build_config.h` | 平台检测、`LIKELY/UNLIKELY`、`ALWAYS_INLINE`、`NOINLINE`、`IMMEDIATE_CRASH` | `build/build_config.h`、`base/compiler_specific.h` |
| `wtf/assertions.h/.cc` | `CHECK` / `DCHECK` / `NOTREACHED` / `SECURITY_DCHECK` | `base/check.h`、`wtf/assertions.h` |
| `wtf/math_extras.h` | 2 的幂、前导零、`Log2Floor`、`AlignUp`、饱和转换 `ClampTo` | `wtf/math_extras.h`、`base/bits.h` |
| `wtf/checked_numeric.h` | 携带"是否溢出"状态的整数 | `base/numerics/checked_math.h` |
| `wtf/type_traits.h` | `IsSubclassOfTemplate`、`IsSpecializationOf`、`IsAnyOf` | `wtf/type_traits.h` |
| `wtf/std_lib_extras.h` | `DEFINE_STATIC_LOCAL`（永不析构的静态对象） | `wtf/std_lib_extras.h`、`base/no_destructor.h` |
| `tests/check_helper.h` | `EXPECT_CHECK_DEATH`：把 CHECK 失败转成异常以便测试 | gtest `EXPECT_DEATH` |

## 1. CHECK 与 DCHECK：安全与性能的分界线

```cpp
#define CHECK(condition)                                                   \
  do {                                                                     \
    if (UNLIKELY(!(condition)))                                            \
      ::WTF::CheckFailed(__FILE__, __LINE__, "CHECK failed: " #condition); \
  } while (0)
```

- **CHECK** 在所有构建中都生效。Chromium 的原则是：*如果条件不成立会导致内存安全问题，
  就必须 CHECK*。例如 `Vector::at()` 的越界检查。崩溃比被利用好。
- **DCHECK** 只在开发构建中生效。关闭时展开为 `(void)sizeof(!(cond))`：
  表达式**不会被求值**（零开销），但仍然参与编译（不会因为没人编译而"腐烂"）。
- `CheckFailed` 是 `NOINLINE [[noreturn]]`：热路径中只剩"比较 + 条件跳转"，
  打印与崩溃代码集中在一个冷函数里，不会膨胀调用方。`UNLIKELY` 进一步让编译器把
  失败分支排到函数末尾。
- `IMMEDIATE_CRASH()` 使用 `__builtin_trap()` 生成非法指令（x86 上是 `ud2`），
  崩溃栈精确、且不会执行任何析构/atexit 逻辑。

**可测试性**：`SetCheckFailureHandlerForTesting()` 允许测试设置一个抛异常的处理函数，
于是 `EXPECT_CHECK_DEATH(stmt)` 可以在同一进程中验证 CHECK 会触发。

## 2. 位运算：容器与分配器的计算核心

- `RoundUpToPowerOfTwo(x)`：`1 << (bits - clz(x - 1))`，HashTable 容量、
  分配器桶大小都用它。
- `Log2Floor(x)`：`bits - 1 - clz(x)`，分配器用它把 size 映射到桶号（step 03）。
- 这些函数都是 `constexpr`，编译期可用；运行时映射到 `LZCNT`/`BSR` 单条指令。

## 3. ClampTo：安全的数值转换

`static_cast<int>(1e20)` 是**未定义行为**。Blink 布局代码中大量 `double → int`，
必须使用饱和转换。实现难点是有符号/无符号混合比较：`-1 < 1u` 在 C++ 中为 `false`！
`internal::SafeLess` 按符号分情况比较（等价于 C++20 `std::cmp_less`）。

## 4. CheckedNumeric：把溢出变成"状态"

```cpp
CheckedNumeric<size_t> bytes = count;
bytes *= sizeof(T);        // 溢出则 valid_ = false
bytes += kHeaderSize;      // 无效状态会一直传播
Allocate(bytes.ValueOrDie());  // 统一在使用点 CHECK
```

"计算分配大小时整数溢出 → 分配过小 → 堆越界写"是经典漏洞链。CheckedNumeric 用
GCC/Clang 的 `__builtin_{add,sub,mul}_overflow`（直接读 CPU 的溢出标志位）实现，
开销极低。后续 Vector、StringImpl 计算分配大小都会使用它。

## 5. DEFINE_STATIC_LOCAL：永不析构的单例

```cpp
DEFINE_STATIC_LOCAL(Counted, instance, (42));
```

在对齐的字节数组上 placement new，**永不析构**：避免进程退出时的析构顺序问题和无谓的
清理开销。C++11 起函数内 static 的初始化是线程安全的（"magic statics"）。
注意宏里用了 `= StaticSingleton<Type> Arguments` 的写法，这是为了避免
`Arguments` 为 `()` 时触发"最令人烦恼的解析"（被当成函数声明）。C++17 保证的
拷贝消除让这里无需拷贝构造函数。

## 测试

`tests/base_test.cc`：CHECK 触发、DCHECK 在不同构建下的求值行为、位运算边界
（0、1、2 的幂）、`ClampTo` 的 NaN/有符号无符号混合、CheckedNumeric 的溢出传播与
`INT_MIN / -1`、静态单例只构造一次。
