cmake_minimum_required(VERSION 3.16)
project(mini_wtf LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  add_compile_options(-Wall -Wextra -Wno-unused-parameter)
elseif(MSVC)
  add_compile_options(/W4 /utf-8)
endif()

# 核心库：src/wtf 下所有 .cc
file(GLOB_RECURSE WTF_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/wtf/*.cc)
add_library(wtf STATIC ${WTF_SOURCES})
target_include_directories(wtf PUBLIC ${CMAKE_SOURCE_DIR}/src)
find_package(Threads REQUIRED)
target_link_libraries(wtf PUBLIC Threads::Threads)
# Debug 构建开启 DCHECK，与 Chromium 的 is_debug / dcheck_always_on 对应
target_compile_definitions(wtf PUBLIC $<$<CONFIG:Debug>:WTF_DCHECK_IS_ON=1>)

# 单元测试：tests 下所有 *_test.cc + 测试框架
enable_testing()
file(GLOB WTF_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/tests/*.cc)
add_executable(wtf_unittests ${WTF_TEST_SOURCES})
target_include_directories(wtf_unittests PRIVATE ${CMAKE_SOURCE_DIR}/tests)
target_link_libraries(wtf_unittests PRIVATE wtf)
add_test(NAME wtf_unittests COMMAND wtf_unittests)

# 基准测试（可选），见 step-18
file(GLOB WTF_BENCH_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/benchmarks/*.cc)
if(WTF_BENCH_SOURCES)
  add_executable(wtf_benchmarks ${WTF_BENCH_SOURCES})
  target_link_libraries(wtf_benchmarks PRIVATE wtf)
endif()
