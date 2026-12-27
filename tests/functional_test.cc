// functional（OnceCallback / RepeatingCallback / BindOnce / BindRepeating）单元测试。
#include "wtf/functional.h"

#include <memory>
#include <string>
#include <thread>

#include "check_helper.h"
#include "mini_test.h"
#include "wtf/allocator/partitions.h"
#include "wtf/ref_counted.h"
#include "wtf/text/string_builder.h"
#include "wtf/text/wtf_string.h"
#include "wtf/vector.h"

namespace WTF {
namespace {

size_t FastMallocCount() {
  return Partitions::FastMallocPartition()->GetStats().allocation_count;
}

int Add(int a, int b) {
  return a + b;
}

int Sum3(int a, int b, int c) {
  return a * 100 + b * 10 + c;
}

void AppendTo(Vector<int>* out, int value) {
  out->push_back(value);
}

int TakeUnique(std::unique_ptr<int> p) {
  return *p;
}

String Concat(const String& a, const String& b) {
  StringBuilder sb;
  sb.Append(a);
  sb.Append(b);
  return sb.ToString();
}

class Counter {
 public:
  void Increment() { ++count_; }
  void IncrementBy(int n) { count_ += n; }
  int Get() const { return count_; }
  int count() const { return count_; }
  WeakPtr<Counter> GetWeakPtr() { return weak_factory_.GetWeakPtr(); }

 private:
  int count_ = 0;
  WeakPtrFactory<Counter> weak_factory_{this};
};

class RefCountedThing : public RefCounted<RefCountedThing> {
  USING_FAST_MALLOC(RefCountedThing);

 public:
  explicit RefCountedThing(int* destroyed) : destroyed_(destroyed) {}
  int Value() const { return 42; }

 private:
  friend class RefCounted<RefCountedThing>;
  friend struct DefaultRefCountedTraits<RefCountedThing>;
  ~RefCountedThing() { ++*destroyed_; }
  int* destroyed_;
};

class DeleteTracker {
 public:
  explicit DeleteTracker(int* deleted) : deleted_(deleted) {}
  ~DeleteTracker() { ++*deleted_; }
  int Value() const { return 7; }

 private:
  int* deleted_;
};

TEST(FunctionalTest, NullCallbacks) {
  OnceCallback<void()> once;
  RepeatingCallback<int(int)> repeating;
  EXPECT_TRUE(once.is_null());
  EXPECT_FALSE(static_cast<bool>(repeating));
  EXPECT_EQ(sizeof(OnceCallback<void()>), sizeof(void*));  // 只有一个指针
  EXPECT_EQ(sizeof(RepeatingCallback<int(int, int)>), sizeof(void*));
}

TEST(FunctionalTest, BindFunctionPartially) {
  OnceCallback<int(int)> add5 = BindOnce(&Add, 5);
  EXPECT_FALSE(add5.is_null());
  EXPECT_EQ(std::move(add5).Run(3), 8);
  EXPECT_TRUE(add5.is_null());  // Run 之后 OnceCallback 为空

  RepeatingCallback<int(int, int)> sum = BindRepeating(&Sum3, 1);
  EXPECT_EQ(sum.Run(2, 3), 123);
  EXPECT_EQ(sum.Run(4, 5), 145);  // 可重复运行
  RepeatingCallback<int()> all_bound = BindRepeating(&Sum3, 7, 8, 9);
  EXPECT_EQ(all_bound.Run(), 789);
}

TEST(FunctionalTest, CapturelessLambda) {
  auto cb = BindRepeating([](int a, int b) { return a - b; }, 10);
  EXPECT_EQ(cb.Run(3), 7);
  auto once = BindOnce([](const String& s) { return s.length(); });
  EXPECT_EQ(std::move(once).Run(String("hello")), 5u);
}

TEST(FunctionalTest, RepeatingCopiesShareBindState) {
  Vector<int> out;
  RepeatingCallback<void(int)> cb = BindRepeating(&AppendTo, &out);
  size_t before = FastMallocCount();
  RepeatingCallback<void(int)> copy = cb;  // 只增加引用计数，不分配
  EXPECT_EQ(FastMallocCount(), before);
  EXPECT_TRUE(copy == cb);
  EXPECT_FALSE(copy == BindRepeating(&AppendTo, &out));
  cb.Run(1);
  copy.Run(2);
  EXPECT_EQ(out.size(), 2u);
  EXPECT_EQ(out[1], 2);
}

TEST(FunctionalTest, OneAllocationPerBind) {
  BindOnce(&Add, 1);  // 预热
  size_t before = FastMallocCount();
  {
    auto cb = BindOnce(&Sum3, 1, 2);
    EXPECT_EQ(FastMallocCount(), before + 1);  // functor + 绑定参数在同一个 BindState 里
    OnceCallback<int(int)> moved = std::move(cb);
    EXPECT_EQ(FastMallocCount(), before + 1);
    EXPECT_EQ(std::move(moved).Run(3), 123);
    EXPECT_EQ(FastMallocCount(), before);  // Run 结束即释放 BindState
  }
  EXPECT_EQ(FastMallocCount(), before);
}

TEST(FunctionalTest, OnceMovesBoundArgs) {
  auto cb = BindOnce(&TakeUnique, std::make_unique<int>(99));
  EXPECT_EQ(std::move(cb).Run(), 99);

  // 未绑定的 move-only 参数
  OnceCallback<int(std::unique_ptr<int>)> unbound = BindOnce(&TakeUnique);
  EXPECT_EQ(std::move(unbound).Run(std::make_unique<int>(5)), 5);
}

TEST(FunctionalTest, RepeatingPassesBoundArgsByConstRef) {
  RepeatingCallback<String(const String&)> cb = BindRepeating(&Concat, String("a-"));
  EXPECT_TRUE(cb.Run(String("b")) == "a-b");
  EXPECT_TRUE(cb.Run(String("c")) == "a-c");  // 绑定的 String 没有被 move 走
}

TEST(FunctionalTest, UnretainedReceiver) {
  Counter counter;
  auto inc = BindRepeating(&Counter::Increment, Unretained(&counter));
  inc.Run();
  inc.Run();
  auto inc_by = BindOnce(&Counter::IncrementBy, Unretained(&counter), 10);
  std::move(inc_by).Run();
  auto get = BindRepeating(&Counter::Get, Unretained(&counter));  // const 方法
  EXPECT_EQ(get.Run(), 12);
}

TEST(FunctionalTest, WeakPtrReceiverCancels) {
  auto counter = std::make_unique<Counter>();
  RepeatingCallback<void(int)> cb = BindRepeating(&Counter::IncrementBy, counter->GetWeakPtr());
  EXPECT_FALSE(cb.IsCancelled());
  EXPECT_TRUE(cb.MaybeValid());
  cb.Run(3);
  EXPECT_EQ(counter->count(), 3);

  counter.reset();  // 对象销毁：WeakPtr 失效
  EXPECT_TRUE(cb.IsCancelled());
  EXPECT_FALSE(cb.MaybeValid());
  cb.Run(5);  // 安全地什么都不做

  auto plain = BindOnce(&Add, 1, 2);
  EXPECT_FALSE(plain.IsCancelled());
}

TEST(FunctionalTest, RetainedRefKeepsObjectAlive) {
  int destroyed = 0;
  RepeatingCallback<int()> cb;
  {
    scoped_refptr<RefCountedThing> thing = MakeRefCounted<RefCountedThing>(&destroyed);
    cb = BindRepeating(&RefCountedThing::Value, RetainedRef(thing.get()));
    auto by_refptr = BindOnce(&RefCountedThing::Value, thing);
    EXPECT_EQ(std::move(by_refptr).Run(), 42);
  }
  EXPECT_EQ(destroyed, 0);  // 回调持有引用
  EXPECT_EQ(cb.Run(), 42);
  cb.Reset();
  EXPECT_EQ(destroyed, 1);
}

TEST(FunctionalTest, OwnedDeletesWithCallback) {
  int deleted = 0;
  {
    auto cb = BindRepeating(&DeleteTracker::Value, Owned(new DeleteTracker(&deleted)));
    EXPECT_EQ(cb.Run(), 7);
    RepeatingCallback<int()> copy = cb;
    cb.Reset();
    EXPECT_EQ(deleted, 0);  // 还有 copy 共享 BindState
    EXPECT_EQ(copy.Run(), 7);
  }
  EXPECT_EQ(deleted, 1);

  // OnceCallback 未运行就被销毁，也会释放所有绑定参数
  auto never_run = BindOnce(&DeleteTracker::Value, Owned(std::make_unique<DeleteTracker>(&deleted)));
  never_run.Reset();
  EXPECT_EQ(deleted, 2);
}

TEST(FunctionalTest, RepeatingConvertsToOnce) {
  RepeatingCallback<int(int)> repeating = BindRepeating(&Add, 1);
  OnceCallback<int(int)> once = repeating;  // 拷贝转换，repeating 仍然可用
  EXPECT_EQ(std::move(once).Run(1), 2);
  EXPECT_EQ(repeating.Run(2), 3);
  OnceCallback<int(int)> moved = std::move(repeating);
  EXPECT_TRUE(repeating.is_null());
  EXPECT_EQ(std::move(moved).Run(10), 11);
}

TEST(FunctionalTest, BindCallbackAsFunctor) {
  RepeatingCallback<int(int, int, int)> base = BindRepeating(&Sum3);
  RepeatingCallback<int(int)> curried = BindRepeating(base, 1, 2);
  EXPECT_EQ(curried.Run(3), 123);
  OnceCallback<int(int, int)> once = BindOnce(&Sum3, 4);
  OnceCallback<int()> fully = BindOnce(std::move(once), 5, 6);
  EXPECT_EQ(std::move(fully).Run(), 456);
}

TEST(FunctionalTest, ThenChainsCallbacks) {
  OnceCallback<String(int)> chain =
      BindOnce(&Add, 1).Then(BindOnce([](int v) { return String::Number(v * 2); }));
  EXPECT_TRUE(std::move(chain).Run(4) == "10");

  Vector<int> out;
  OnceCallback<void(int)> void_chain =
      BindOnce(&AppendTo, &out).Then(BindOnce(&AppendTo, &out, -1));
  std::move(void_chain).Run(8);
  EXPECT_EQ(out.size(), 2u);
  EXPECT_EQ(out[0], 8);
  EXPECT_EQ(out[1], -1);
}

TEST(FunctionalTest, CallbackSurvivesSelfReset) {
  struct Holder {
    RepeatingCallback<void()> cb;
    int runs = 0;
    void Run() {
      ++runs;
      cb.Reset();  // 运行中销毁自己持有的回调
    }
  };
  Holder holder;
  holder.cb = BindRepeating(&Holder::Run, Unretained(&holder));
  holder.cb.Run();
  EXPECT_EQ(holder.runs, 1);
  EXPECT_TRUE(holder.cb.is_null());
}

TEST(FunctionalTest, RepeatingCopiesAcrossThreads) {
  // BindState 的引用计数是原子的：在多线程中拷贝/销毁同一个回调是安全的
  int destroyed = 0;
  {
    RepeatingCallback<int(int)> cb =
        BindRepeating([](int* unused, int x) { return x + 1; }, &destroyed);
    std::thread threads[4];
    int results[4] = {};
    for (int t = 0; t < 4; ++t) {
      threads[t] = std::thread([&cb, &results, t] {
        int total = 0;
        for (int i = 0; i < 1000; ++i) {
          RepeatingCallback<int(int)> copy = cb;
          total += copy.Run(0);
        }
        results[t] = total;
      });
    }
    for (auto& t : threads)
      t.join();
    for (int r : results)
      EXPECT_EQ(r, 1000);
  }
}

TEST(FunctionalTest, RunNullCallbackDies) {
  RepeatingCallback<void()> cb;
#if WTF_DCHECK_IS_ON
  EXPECT_CHECK_DEATH(cb.Run());
#endif
  OnceCallback<int()> once = BindOnce(&Add, 1, 1);
  OnceCallback<int()> other = std::move(once);
  EXPECT_CHECK_DEATH(std::move(once).Then(BindOnce([](int) {})));  // Then 在空回调上 CHECK
  EXPECT_EQ(std::move(other).Run(), 2);
}

}  // namespace
}  // namespace WTF
