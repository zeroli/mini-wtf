#include "wtf/assertions.h"

#include <atomic>
#include <cstdio>

namespace WTF {

namespace {
std::atomic<CheckFailureHandler> g_failure_handler{nullptr};
}  // namespace

void SetCheckFailureHandlerForTesting(CheckFailureHandler handler) {
  g_failure_handler.store(handler, std::memory_order_release);
}

void CheckFailed(const char* file, int line, const char* message) {
  if (CheckFailureHandler handler =
          g_failure_handler.load(std::memory_order_acquire)) {
    handler(file, line, message);
  }
  std::fprintf(stderr, "[mini-wtf] %s:%d: %s\n", file, line, message);
  std::fflush(stderr);
  IMMEDIATE_CRASH();
}

}  // namespace WTF
