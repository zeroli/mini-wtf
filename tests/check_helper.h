// 测试辅助：把 CHECK 失败转换成 C++ 异常，从而可以在单元测试里验证
// "某操作应当触发 CHECK"，而不必真的让进程崩溃（类似 gtest 的 EXPECT_DEATH）。
#ifndef TESTS_CHECK_HELPER_H_
#define TESTS_CHECK_HELPER_H_

#include <stdexcept>
#include <string>

#include "wtf/assertions.h"

namespace test_util {

struct CheckFailure : std::runtime_error {
  using std::runtime_error::runtime_error;
};

inline void ThrowingHandler(const char*, int, const char* message) {
  throw CheckFailure(message);
}

// RAII：作用域内 CHECK 失败抛 CheckFailure。
class ScopedCheckThrows {
 public:
  ScopedCheckThrows() { WTF::SetCheckFailureHandlerForTesting(&ThrowingHandler); }
  ~ScopedCheckThrows() { WTF::SetCheckFailureHandlerForTesting(nullptr); }
};

}  // namespace test_util

// 断言 statement 会触发 CHECK 失败。
#define EXPECT_CHECK_DEATH(statement)                       \
  do {                                                      \
    ::test_util::ScopedCheckThrows scoped_check_throws_;    \
    bool check_fired_ = false;                              \
    try {                                                   \
      statement;                                            \
    } catch (const ::test_util::CheckFailure&) {            \
      check_fired_ = true;                                  \
    }                                                       \
    EXPECT_TRUE(check_fired_);                              \
  } while (0)

#endif  // TESTS_CHECK_HELPER_H_
