// mini-wtf 微基准：把各个 WTF 组件与对应的 std 实现放在同一台机器、同一编译选项下对比。
//
// 用法（必须用 Release 构建，Debug 下 DCHECK 与 -O0 会让数字毫无意义）：
//   ./build.ps1 -Config Release
//   build/Release/wtf_benchmarks.exe            # 全部
//   build/Release/wtf_benchmarks.exe HashMap    # 只跑名字包含 HashMap 的用例
//
// 方法：每个用例重复 kTrials 次，取最快的一次（最少受调度/缓存冷启动干扰），
// 报告"每次操作的纳秒数"。这是教学用的简易计时器，不能替代 Google Benchmark
// 那样的统计严谨性；数字只用于观察数量级与趋势。
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <numeric>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "wtf/allocator/partitions.h"
#include "wtf/bit_vector.h"
#include "wtf/deque.h"
#include "wtf/functional.h"
#include "wtf/hash_map.h"
#include "wtf/hash_set.h"
#include "wtf/text/atomic_string.h"
#include "wtf/text/string_builder.h"
#include "wtf/text/wtf_string.h"
#include "wtf/vector.h"
#include "wtf/wtf.h"

namespace {

// 阻止编译器把"结果没人用"的计算整个删掉。
template <typename T>
inline void DoNotOptimize(const T& value) {
#if defined(__GNUC__) || defined(__clang__)
  asm volatile("" : : "r,m"(value) : "memory");
#else
  static volatile const void* sink;
  sink = &value;
#endif
}

constexpr int kTrials = 7;

// 运行 body() kTrials 次，返回最快一次的 ns/op（body 内执行 ops 次操作）。
template <typename Body>
double MeasureNsPerOp(size_t ops, Body body) {
  using Clock = std::chrono::steady_clock;
  body();  // 预热：让分配器、缓存、分支预测器进入稳态
  double best = 1e300;
  for (int i = 0; i < kTrials; ++i) {
    auto start = Clock::now();
    body();
    auto end = Clock::now();
    double ns = std::chrono::duration<double, std::nano>(end - start).count();
    if (ns < best)
      best = ns;
  }
  return best / static_cast<double>(ops);
}

const char* g_filter = nullptr;

bool Selected(const char* name) {
  return !g_filter || std::strstr(name, g_filter);
}

void PrintHeader() {
  std::printf("%-44s %12s %12s %8s\n", "case", "WTF ns/op", "std ns/op", "std/WTF");
  std::printf("%s\n", std::string(80, '-').c_str());
}

void Report(const char* name, double wtf_ns, double std_ns) {
  std::printf("%-44s %12.2f %12.2f %7.2fx\n", name, wtf_ns, std_ns, std_ns / wtf_ns);
}

template <typename WtfBody, typename StdBody>
void Compare(const char* name, size_t ops, WtfBody wtf_body, StdBody std_body) {
  if (!Selected(name))
    return;
  double w = MeasureNsPerOp(ops, wtf_body);
  double s = MeasureNsPerOp(ops, std_body);
  Report(name, w, s);
}

// 1..n 的随机排列。HashMap<int> 的空值是 0、删除值是 -1，所以键从 1 开始。
std::vector<int> ShuffledKeys(int n) {
  std::vector<int> keys(n);
  std::iota(keys.begin(), keys.end(), 1);
  std::mt19937 rng(12345);
  std::shuffle(keys.begin(), keys.end(), rng);
  return keys;
}

// ---------------------------------------------------------------------------
// Vector
// ---------------------------------------------------------------------------
void BenchVector() {
  // 短命的小容器：内联缓冲区让 WTF 完全不分配堆内存。
  constexpr size_t kRounds = 200000;
  Compare(
      "Vector<int,16> 8x push_back (per container)", kRounds,
      [] {
        for (size_t r = 0; r < kRounds; ++r) {
          WTF::Vector<int, 16> v;
          for (int i = 0; i < 8; ++i)
            v.push_back(i);
          DoNotOptimize(v.data());
        }
      },
      [] {
        for (size_t r = 0; r < kRounds; ++r) {
          std::vector<int> v;
          for (int i = 0; i < 8; ++i)
            v.push_back(i);
          DoNotOptimize(v.data());
        }
      });

  constexpr int kN = 1000000;
  Compare(
      "Vector<int> push_back 1M (per element)", kN,
      [] {
        WTF::Vector<int> v;
        for (int i = 0; i < kN; ++i)
          v.push_back(i);
        DoNotOptimize(v.data());
      },
      [] {
        std::vector<int> v;
        for (int i = 0; i < kN; ++i)
          v.push_back(i);
        DoNotOptimize(v.data());
      });
  // 预留容量后两者的循环体完全一样；上一项的差距全部来自扩容策略（见文档）。
  Compare(
      "Vector<int> reserve + push_back 1M", kN,
      [] {
        WTF::Vector<int> v;
        v.reserve(kN);
        for (int i = 0; i < kN; ++i)
          v.push_back(i);
        DoNotOptimize(v.data());
      },
      [] {
        std::vector<int> v;
        v.reserve(kN);
        for (int i = 0; i < kN; ++i)
          v.push_back(i);
        DoNotOptimize(v.data());
      });
}

// ---------------------------------------------------------------------------
// HashMap / HashSet：开放寻址 vs 链式桶
// ---------------------------------------------------------------------------
void BenchHashMap() {
  constexpr int kN = 200000;
  static const std::vector<int> keys = ShuffledKeys(kN);

  Compare(
      "HashMap<int,int> insert 200K", kN,
      [] {
        WTF::HashMap<int, int> map;
        for (int k : keys)
          map.insert(k, k);
        DoNotOptimize(map.size());
      },
      [] {
        std::unordered_map<int, int> map;
        for (int k : keys)
          map.emplace(k, k);
        DoNotOptimize(map.size());
      });

  WTF::HashMap<int, int> wtf_map;
  std::unordered_map<int, int> std_map;
  for (int k : keys) {
    wtf_map.insert(k, k);
    std_map.emplace(k, k);
  }
  // 查找顺序必须与插入顺序不同：否则 unordered_map 的节点按插入顺序分配，
  // 查找就变成了顺序访存，测出来的是"预取器有多好"而不是哈希表。
  std::vector<int> lookup = keys;
  std::shuffle(lookup.begin(), lookup.end(), std::mt19937(999));
  Compare(
      "HashMap<int,int> find hit 200K", kN,
      [&] {
        long long sum = 0;
        for (int k : lookup)
          sum += wtf_map.find(k)->value;
        DoNotOptimize(sum);
      },
      [&] {
        long long sum = 0;
        for (int k : lookup)
          sum += std_map.find(k)->second;
        DoNotOptimize(sum);
      });
  Compare(
      "HashMap<int,int> find miss 200K", kN,
      [&] {
        int hits = 0;
        for (int k : keys)
          hits += wtf_map.Contains(k + kN);
        DoNotOptimize(hits);
      },
      [&] {
        int hits = 0;
        for (int k : keys)
          hits += std_map.count(k + kN) != 0;
        DoNotOptimize(hits);
      });

  Compare(
      "HashSet<int> insert+erase 200K", kN,
      [] {
        WTF::HashSet<int> set;
        for (int k : keys)
          set.insert(k);
        for (int k : keys)
          set.erase(k);
        DoNotOptimize(set.size());
      },
      [] {
        std::unordered_set<int> set;
        for (int k : keys)
          set.insert(k);
        for (int k : keys)
          set.erase(k);
        DoNotOptimize(set.size());
      });
}

// ---------------------------------------------------------------------------
// Deque：环形缓冲 vs 分块数组
// ---------------------------------------------------------------------------
void BenchDeque() {
  constexpr int kN = 1000000;
  Compare(
      "Deque<int> FIFO queue (window 64) 1M", kN,
      [] {
        WTF::Deque<int> q;
        long long sum = 0;
        for (int i = 0; i < kN; ++i) {
          q.push_back(i);
          if (q.size() > 64) {
            sum += q.front();
            q.pop_front();
          }
        }
        DoNotOptimize(sum);
      },
      [] {
        std::deque<int> q;
        long long sum = 0;
        for (int i = 0; i < kN; ++i) {
          q.push_back(i);
          if (q.size() > 64) {
            sum += q.front();
            q.pop_front();
          }
        }
        DoNotOptimize(sum);
      });
}

// ---------------------------------------------------------------------------
// 字符串：AtomicString 指针比较 / 缓存哈希 vs std::string
// ---------------------------------------------------------------------------
std::vector<std::string> MakeNames(int n) {
  std::vector<std::string> names;
  names.reserve(n);
  for (int i = 0; i < n; ++i)
    names.push_back("data-attribute-name-with-long-prefix-" + std::to_string(i));
  return names;
}

void BenchStrings() {
  constexpr int kN = 10000;
  static const std::vector<std::string> names = MakeNames(kN);

  // 两份内容相同但独立构造的字符串做相等比较：
  // AtomicString 去重后是同一个 StringImpl，比较就是一次指针比较。
  {
    std::vector<WTF::AtomicString> a1, a2;
    std::vector<std::string> s1, s2;
    for (const auto& n : names) {
      a1.emplace_back(n.c_str());
      a2.emplace_back(n.c_str());
      s1.push_back(n);
      s2.push_back(n);
    }
    constexpr int kRepeat = 100;
    Compare(
        "AtomicString == (same content, ~40 chars)", size_t(kN) * kRepeat,
        [&] {
          int eq = 0;
          for (int r = 0; r < kRepeat; ++r)
            for (int i = 0; i < kN; ++i)
              eq += a1[i] == a2[i];
          DoNotOptimize(eq);
        },
        [&] {
          int eq = 0;
          for (int r = 0; r < kRepeat; ++r)
            for (int i = 0; i < kN; ++i)
              eq += s1[i] == s2[i];
          DoNotOptimize(eq);
        });

    // 以字符串为键查表：WTF 直接用 StringImpl 中缓存的哈希；std 每次查找都重新哈希整个字符串。
    WTF::HashMap<WTF::AtomicString, int> wtf_map;
    std::unordered_map<std::string, int> std_map;
    for (int i = 0; i < kN; ++i) {
      wtf_map.insert(a1[i], i);
      std_map.emplace(s1[i], i);
    }
    Compare(
        "HashMap<AtomicString,int> find 10K x100", size_t(kN) * kRepeat,
        [&] {
          long long sum = 0;
          for (int r = 0; r < kRepeat; ++r)
            for (int i = 0; i < kN; ++i)
              sum += wtf_map.find(a2[i])->value;
          DoNotOptimize(sum);
        },
        [&] {
          long long sum = 0;
          for (int r = 0; r < kRepeat; ++r)
            for (int i = 0; i < kN; ++i)
              sum += std_map.find(s2[i])->second;
          DoNotOptimize(sum);
        });
  }

  // 从原始字符构造：AtomicString 需要查全局表（命中时不分配），
  // std::string 要分配并拷贝。
  Compare(
      "AtomicString(chars) existing 10K", kN,
      [] {
        for (const auto& n : names) {
          WTF::AtomicString a(n.c_str(), static_cast<wtf_size_t>(n.size()));
          DoNotOptimize(a.Impl());
        }
      },
      [] {
        for (const auto& n : names) {
          std::string s(n.c_str(), n.size());
          DoNotOptimize(s.data());
        }
      });
}

// 拼接 pieces 个 8 字符片段并产出最终字符串。
// WTF 的 ToString() 要把可变缓冲区拷贝成不可变的 StringImpl，std::string 没有这一步。
void BenchBuild(const char* name, int pieces) {
  Compare(
      name, pieces,
      [pieces] {
        WTF::StringBuilder sb;
        for (int i = 0; i < pieces; ++i)
          sb.Append("abcdefgh", 8);
        WTF::String s = sb.ToString();
        DoNotOptimize(s.Impl());
      },
      [pieces] {
        std::string s;
        for (int i = 0; i < pieces; ++i)
          s.append("abcdefgh", 8);
        DoNotOptimize(s.data());
      });
}

void BenchStringBuilder() {
  constexpr int kPieces = 10000;
  // 32 KB：最终结果落在分桶范围内（<= 64 KiB）。
  BenchBuild("StringBuilder 4K x 8 chars + ToString", 4000);
  // 80 KB：缓冲区扩容与 ToString 都走直接映射，每次都是一次系统调用 + 缺页。
  BenchBuild("StringBuilder 10K x 8 chars + ToString", kPieces);
  Compare(
      "StringBuilder AppendNumber 10K", kPieces,
      [] {
        WTF::StringBuilder sb;
        for (int i = 0; i < kPieces; ++i)
          sb.AppendNumber(i);
        WTF::String s = sb.ToString();
        DoNotOptimize(s.Impl());
      },
      [] {
        std::string s;
        for (int i = 0; i < kPieces; ++i)
          s += std::to_string(i);
        DoNotOptimize(s.data());
      });
}

// ---------------------------------------------------------------------------
// PartitionAlloc vs 系统 malloc
// ---------------------------------------------------------------------------
void BenchAllocator() {
  constexpr int kN = 100000;
  static const std::vector<size_t> sizes = [] {
    std::vector<size_t> v(kN);
    std::mt19937 rng(7);
    std::uniform_int_distribution<size_t> dist(8, 256);
    for (auto& s : v)
      s = dist(rng);
    return v;
  }();
  static std::vector<void*> ptrs(kN);

  Compare(
      "FastMalloc/FastFree 8..256B batch 100K", kN,
      [] {
        for (int i = 0; i < kN; ++i)
          ptrs[i] = WTF::Partitions::FastMalloc(sizes[i]);
        for (int i = 0; i < kN; ++i)
          WTF::Partitions::FastFree(ptrs[i]);
        DoNotOptimize(ptrs.data());
      },
      [] {
        for (int i = 0; i < kN; ++i)
          ptrs[i] = std::malloc(sizes[i]);
        for (int i = 0; i < kN; ++i)
          std::free(ptrs[i]);
        DoNotOptimize(ptrs.data());
      });
  Compare(
      "FastMalloc/FastFree 64B alloc-free pair", kN,
      [] {
        for (int i = 0; i < kN; ++i) {
          void* p = WTF::Partitions::FastMalloc(64);
          DoNotOptimize(p);
          WTF::Partitions::FastFree(p);
        }
      },
      [] {
        for (int i = 0; i < kN; ++i) {
          void* p = std::malloc(64);
          DoNotOptimize(p);
          std::free(p);
        }
      });
}

// ---------------------------------------------------------------------------
// 回调：BindOnce vs std::function
// ---------------------------------------------------------------------------
int AddThree(int a, int b, int c) {
  return a + b + c;
}

// 真实代码里回调总是"创建在一处、运行在另一处"（例如投递到任务队列），编译器看不到目标。
// 两边都先 DoNotOptimize(回调对象) 让它逃逸，否则 GCC 会把 std::function 整个内联掉（测出 0 ns）。
void BenchCallbacks() {
  constexpr int kN = 200000;
  Compare(
      "BindOnce(f,a,b) + Run(c)", kN,
      [] {
        long long sum = 0;
        for (int i = 0; i < kN; ++i) {
          WTF::OnceCallback<int(int)> cb = WTF::BindOnce(&AddThree, i, 1);
          DoNotOptimize(cb);
          sum += std::move(cb).Run(2);
        }
        DoNotOptimize(sum);
      },
      [] {
        long long sum = 0;
        for (int i = 0; i < kN; ++i) {
          std::function<int(int)> fn = std::bind(&AddThree, i, 1, std::placeholders::_1);
          DoNotOptimize(fn);
          sum += fn(2);
        }
        DoNotOptimize(sum);
      });

  WTF::RepeatingCallback<int(int)> rcb = WTF::BindRepeating(&AddThree, 3, 1);
  std::function<int(int)> fn = std::bind(&AddThree, 3, 1, std::placeholders::_1);
  constexpr int kCalls = 2000000;
  Compare(
      "RepeatingCallback Run (call only)", kCalls,
      [&] {
        long long sum = 0;
        for (int i = 0; i < kCalls; ++i) {
          DoNotOptimize(rcb);
          sum += rcb.Run(i);
        }
        DoNotOptimize(sum);
      },
      [&] {
        long long sum = 0;
        for (int i = 0; i < kCalls; ++i) {
          DoNotOptimize(fn);
          sum += fn(i);
        }
        DoNotOptimize(sum);
      });
}

// ---------------------------------------------------------------------------
// BitVector vs std::vector<bool>
// ---------------------------------------------------------------------------
void BenchBitVector() {
  constexpr size_t kRounds = 500000;
  Compare(
      "BitVector small (<=63 bits) create+set", kRounds,
      [] {
        for (size_t r = 0; r < kRounds; ++r) {
          WTF::BitVector bits;
          bits.Set(r & 31);
          bits.Set(40);
          DoNotOptimize(bits);
        }
      },
      [] {
        for (size_t r = 0; r < kRounds; ++r) {
          std::vector<bool> bits(63);
          bits[r & 31] = true;
          bits[40] = true;
          DoNotOptimize(bits);
        }
      });

  constexpr int kBits = 1 << 20;
  Compare(
      "BitVector 1M bits BitCount", kBits,
      [] {
        static WTF::BitVector bits = [] {
          WTF::BitVector b(kBits);
          for (int i = 0; i < kBits; i += 3)
            b.QuickSet(i);
          return b;
        }();
        DoNotOptimize(bits.BitCount());
      },
      [] {
        static std::vector<bool> bits = [] {
          std::vector<bool> b(kBits);
          for (int i = 0; i < kBits; i += 3)
            b[i] = true;
          return b;
        }();
        DoNotOptimize(std::count(bits.begin(), bits.end(), true));
      });
}

}  // namespace

int main(int argc, char** argv) {
  WTF::Initialize();
  if (argc > 1)
    g_filter = argv[1];
#if WTF_DCHECK_IS_ON
  std::printf("警告：这是 Debug 构建，数字没有参考价值，请使用 Release。\n\n");
#endif
  PrintHeader();
  BenchVector();
  BenchHashMap();
  BenchDeque();
  BenchStrings();
  BenchStringBuilder();
  BenchAllocator();
  BenchCallbacks();
  BenchBitVector();
  return 0;
}
