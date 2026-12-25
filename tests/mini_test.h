// mini_test：一个极简的 gtest 风格单元测试框架。
//
// 设计要点（也是 gtest 的核心原理）：
//   1. TEST(Suite, Name) 宏展开为一个类 + 一个静态注册器对象。
//      静态对象在 main() 之前构造，构造函数把测试登记到全局注册表，
//      这就是"自注册"——新增测试文件无需修改任何地方。
//   2. EXPECT_* 失败只记录，测试继续；ASSERT_* 失败则 return 结束当前测试。
//   3. 值打印借助 SFINAE：类型支持 operator<< 就打印，否则打印占位符。
#ifndef MINI_TEST_H_
#define MINI_TEST_H_

#include <cstdio>
#include <cstring>
#include <functional>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace mini_test {

struct TestInfo {
  const char* suite;
  const char* name;
  std::function<void()> body;
};

inline std::vector<TestInfo>& Registry() {
  static std::vector<TestInfo> tests;
  return tests;
}

// 当前测试是否已失败
inline bool& CurrentFailed() {
  static bool failed = false;
  return failed;
}

struct Registrar {
  Registrar(const char* suite, const char* name, std::function<void()> body) {
    Registry().push_back({suite, name, std::move(body)});
  }
};

// ---- 值打印 ----
template <typename T, typename = void>
struct IsStreamable : std::false_type {};
template <typename T>
struct IsStreamable<T, std::void_t<decltype(std::declval<std::ostream&>()
                                            << std::declval<const T&>())>>
    : std::true_type {};

template <typename T>
std::string PrintValue(const T& v) {
  if constexpr (std::is_same_v<T, std::nullptr_t>) {
    return "nullptr";
  } else if constexpr (std::is_same_v<T, bool>) {
    return v ? "true" : "false";
  } else if constexpr (std::is_same_v<T, char> ||
                       std::is_same_v<T, unsigned char> ||
                       std::is_same_v<T, signed char> ||
                       std::is_same_v<T, char16_t>) {
    return std::to_string(static_cast<int>(v));
  } else if constexpr (IsStreamable<T>::value) {
    std::ostringstream os;
    os << v;
    return os.str();
  } else {
    return "<unprintable>";
  }
}

inline void ReportFailure(const char* file, int line, const std::string& msg) {
  CurrentFailed() = true;
  std::printf("  %s:%d: Failure\n    %s\n", file, line, msg.c_str());
}

template <typename A, typename B, typename Op>
bool CompareAndReport(const char* file, int line, const char* expr_a,
                      const char* expr_b, const char* op_str, const A& a,
                      const B& b, Op op) {
  if (op(a, b))
    return true;
  ReportFailure(file, line,
                std::string("Expected: ") + expr_a + " " + op_str + " " +
                    expr_b + "\n      actual: " + PrintValue(a) + " vs " +
                    PrintValue(b));
  return false;
}

inline int RunAllTests(int argc, char** argv) {
  std::string filter;
  for (int i = 1; i < argc; ++i) {
    if (std::strncmp(argv[i], "--filter=", 9) == 0)
      filter = argv[i] + 9;
  }
  int run = 0;
  std::vector<std::string> failed;
  for (auto& t : Registry()) {
    std::string full = std::string(t.suite) + "." + t.name;
    if (!filter.empty() && full.find(filter) == std::string::npos)
      continue;
    ++run;
    CurrentFailed() = false;
    std::printf("[ RUN      ] %s\n", full.c_str());
    t.body();
    if (CurrentFailed()) {
      failed.push_back(full);
      std::printf("[  FAILED  ] %s\n", full.c_str());
    } else {
      std::printf("[       OK ] %s\n", full.c_str());
    }
  }
  std::printf("[==========] %d tests ran.\n", run);
  if (failed.empty()) {
    std::printf("[  PASSED  ] all %d tests.\n", run);
    return 0;
  }
  std::printf("[  FAILED  ] %zu tests:\n", failed.size());
  for (auto& f : failed)
    std::printf("    %s\n", f.c_str());
  return 1;
}

}  // namespace mini_test

#define MT_CONCAT_(a, b) a##b
#define MT_CONCAT(a, b) MT_CONCAT_(a, b)

#define TEST(suite, name)                                               \
  static void MT_CONCAT(suite, MT_CONCAT(_, MT_CONCAT(name, _Body)))(); \
  static ::mini_test::Registrar MT_CONCAT(                              \
      suite, MT_CONCAT(_, MT_CONCAT(name, _Registrar)))(                \
      #suite, #name, &MT_CONCAT(suite, MT_CONCAT(_, MT_CONCAT(name, _Body)))); \
  static void MT_CONCAT(suite, MT_CONCAT(_, MT_CONCAT(name, _Body)))()

#define MT_CMP_(a, b, op, on_fail)                                         \
  do {                                                                     \
    if (!::mini_test::CompareAndReport(                                    \
            __FILE__, __LINE__, #a, #b, #op, (a), (b),                     \
            [](const auto& x, const auto& y) { return bool(x op y); }))    \
      on_fail;                                                             \
  } while (0)

#define MT_BOOL_(cond, expected, on_fail)                                  \
  do {                                                                     \
    if (bool(cond) != (expected)) {                                        \
      ::mini_test::ReportFailure(__FILE__, __LINE__,                       \
                                 std::string("Expected ") + #cond +        \
                                     " to be " + #expected);               \
      on_fail;                                                             \
    }                                                                      \
  } while (0)

#define MT_NOTHING_ (void)0

#define EXPECT_EQ(a, b) MT_CMP_(a, b, ==, MT_NOTHING_)
#define EXPECT_NE(a, b) MT_CMP_(a, b, !=, MT_NOTHING_)
#define EXPECT_LT(a, b) MT_CMP_(a, b, <, MT_NOTHING_)
#define EXPECT_LE(a, b) MT_CMP_(a, b, <=, MT_NOTHING_)
#define EXPECT_GT(a, b) MT_CMP_(a, b, >, MT_NOTHING_)
#define EXPECT_GE(a, b) MT_CMP_(a, b, >=, MT_NOTHING_)
#define EXPECT_TRUE(c) MT_BOOL_(c, true, MT_NOTHING_)
#define EXPECT_FALSE(c) MT_BOOL_(c, false, MT_NOTHING_)

#define ASSERT_EQ(a, b) MT_CMP_(a, b, ==, return)
#define ASSERT_NE(a, b) MT_CMP_(a, b, !=, return)
#define ASSERT_LT(a, b) MT_CMP_(a, b, <, return)
#define ASSERT_GE(a, b) MT_CMP_(a, b, >=, return)
#define ASSERT_TRUE(c) MT_BOOL_(c, true, return)
#define ASSERT_FALSE(c) MT_BOOL_(c, false, return)

#endif  // MINI_TEST_H_
