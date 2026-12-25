// 编译器 / 平台相关的基础宏。
//
// 对应 Blink 中的 base/compiler_specific.h + build/build_config.h。
// 这些宏是所有高性能代码的"地基"：分支预测提示、强制内联、禁止内联等。
#ifndef WTF_BUILD_CONFIG_H_
#define WTF_BUILD_CONFIG_H_

#include <cstddef>
#include <cstdint>

#if !defined(__GNUC__) && !defined(__clang__)
#error "mini-wtf 目前只支持 GCC / Clang（依赖 __builtin_* 内建函数）"
#endif

// ---- 平台 ----
#if defined(_WIN32)
#define WTF_OS_WIN 1
#else
#define WTF_OS_POSIX 1
#endif

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFull
#define WTF_ARCH_CPU_64_BITS 1
#else
#define WTF_ARCH_CPU_32_BITS 1
#endif

// ---- DCHECK 开关 ----
// 由构建系统在 Debug 下定义 WTF_DCHECK_IS_ON=1；未定义视为关闭。
#ifndef WTF_DCHECK_IS_ON
#define WTF_DCHECK_IS_ON 0
#endif

// ---- 编译器提示 ----
// LIKELY/UNLIKELY：告诉编译器分支的概率，让热路径代码在指令布局上连续，
// 冷路径（如错误处理）被移到函数末尾，提升 i-cache 命中率。
#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)

// 强制内联：用于极小且极热的函数（如 Vector::operator[]）。
#define ALWAYS_INLINE inline __attribute__((always_inline))
// 禁止内联：用于冷路径（如扩容、报错），避免把大段冷代码内联进热函数。
#define NOINLINE __attribute__((noinline))
// 标记函数不会返回。
#define WTF_NORETURN __attribute__((noreturn))

// 立即崩溃：Chromium 用 IMMEDIATE_CRASH() 生成一条非法指令，
// 让崩溃点精确停在出错位置，且不经过任何可能被利用的清理逻辑。
#define IMMEDIATE_CRASH() __builtin_trap()

// 禁止拷贝与赋值的便捷宏（Chromium 现已推荐直接写 = delete）。
#define WTF_DISALLOW_COPY_AND_ASSIGN(TypeName) \
  TypeName(const TypeName&) = delete;          \
  TypeName& operator=(const TypeName&) = delete

#endif  // WTF_BUILD_CONFIG_H_
