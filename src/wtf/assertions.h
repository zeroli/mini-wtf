// 断言体系：CHECK / DCHECK / NOTREACHED / SECURITY_DCHECK。
//
// Chromium 的断言分两类：
//   - CHECK(x)：任何构建都生效，失败立即崩溃。用于"如果不成立就会出现安全漏洞"的
//     条件，例如越界访问。宁可崩溃，也不能带着损坏的内存继续运行。
//   - DCHECK(x)：仅在开启 DCHECK 的构建中生效，用于开发期发现逻辑错误，
//     Release 下完全消失（表达式也不会求值），零开销。
//
// 实现技巧：失败路径调用一个 NOINLINE + noreturn 的函数，热路径里只剩一次比较与
// 一个条件跳转，失败处理代码不会污染调用者的指令缓存。
#ifndef WTF_ASSERTIONS_H_
#define WTF_ASSERTIONS_H_

#include "wtf/build_config.h"

namespace WTF {

// 断言失败时调用的处理函数类型。
using CheckFailureHandler = void (*)(const char* file, int line,
                                     const char* message);

// 测试专用：设置失败处理函数。处理函数可以抛异常来"拦截"崩溃；
// 若处理函数正常返回，仍会 IMMEDIATE_CRASH()。传入 nullptr 恢复默认行为。
void SetCheckFailureHandlerForTesting(CheckFailureHandler handler);

// 冷路径：打印信息并崩溃。
[[noreturn]] NOINLINE void CheckFailed(const char* file, int line,
                                       const char* message);

}  // namespace WTF

#define CHECK(condition)                                                 \
  do {                                                                   \
    if (UNLIKELY(!(condition)))                                          \
      ::WTF::CheckFailed(__FILE__, __LINE__, "CHECK failed: " #condition); \
  } while (0)

#define CHECK_EQ(a, b) CHECK((a) == (b))
#define CHECK_NE(a, b) CHECK((a) != (b))
#define CHECK_LT(a, b) CHECK((a) < (b))
#define CHECK_LE(a, b) CHECK((a) <= (b))
#define CHECK_GT(a, b) CHECK((a) > (b))
#define CHECK_GE(a, b) CHECK((a) >= (b))

#if WTF_DCHECK_IS_ON
#define DCHECK(condition)                                                  \
  do {                                                                     \
    if (UNLIKELY(!(condition)))                                            \
      ::WTF::CheckFailed(__FILE__, __LINE__, "DCHECK failed: " #condition); \
  } while (0)
#else
// sizeof 包裹：表达式不会被求值，但仍会做语法与类型检查，
// 避免 Release 下出现"变量未使用"警告，也避免 DCHECK 里的代码悄悄失效。
#define DCHECK(condition) \
  do {                    \
    (void)sizeof(!(condition)); \
  } while (0)
#endif

#define DCHECK_EQ(a, b) DCHECK((a) == (b))
#define DCHECK_NE(a, b) DCHECK((a) != (b))
#define DCHECK_LT(a, b) DCHECK((a) < (b))
#define DCHECK_LE(a, b) DCHECK((a) <= (b))
#define DCHECK_GT(a, b) DCHECK((a) > (b))
#define DCHECK_GE(a, b) DCHECK((a) >= (b))

// 安全相关断言：在 Blink 中由 ENABLE_SECURITY_ASSERT 控制，这里等同 DCHECK。
#define SECURITY_DCHECK(condition) DCHECK(condition)

// 不应到达的代码路径。
#define NOTREACHED() ::WTF::CheckFailed(__FILE__, __LINE__, "NOTREACHED")

#endif  // WTF_ASSERTIONS_H_
