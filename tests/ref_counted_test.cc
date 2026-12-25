#include <atomic>
#include <thread>
#include <vector>

#include "check_helper.h"
#include "mini_test.h"
#include "wtf/ref_counted.h"
#include "wtf/weak_ptr.h"

namespace {

int g_destroyed = 0;

class Node : public RefCounted<Node> {
 public:
  explicit Node(int v) : value(v) {}
  int value;

 private:
  friend struct WTF::DefaultRefCountedTraits<Node>;
  ~Node() { ++g_destroyed; }
};

class Base : public RefCounted<Base> {
 public:
  virtual ~Base() { ++g_destroyed; }
};
class Derived : public Base {
 public:
  ~Derived() override { ++g_destroyed; }
};

}  // namespace

TEST(RefCounted, AdoptAndRelease) {
  g_destroyed = 0;
  {
    scoped_refptr<Node> a = WTF::MakeRefCounted<Node>(5);
    EXPECT_TRUE(a->HasOneRef());
    EXPECT_EQ(a->value, 5);
    {
      scoped_refptr<Node> b = a;  // 拷贝 +1
      EXPECT_FALSE(a->HasOneRef());
      scoped_refptr<Node> c = std::move(b);  // 移动不改变计数
      EXPECT_TRUE(b == nullptr);
      EXPECT_EQ(c.get(), a.get());
    }
    EXPECT_TRUE(a->HasOneRef());
    EXPECT_EQ(g_destroyed, 0);
  }
  EXPECT_EQ(g_destroyed, 1);
}

TEST(RefCounted, SelfAssignAndReset) {
  g_destroyed = 0;
  scoped_refptr<Node> a = WTF::MakeRefCounted<Node>(1);
  scoped_refptr<Node>& alias = a;
  a = alias;  // 自赋值安全
  EXPECT_TRUE(a->HasOneRef());
  scoped_refptr<Node> raw_wrapped = WTF::WrapRefCounted(a.get());
  EXPECT_FALSE(a->HasOneRef());
  raw_wrapped.reset();
  a = nullptr;
  EXPECT_EQ(g_destroyed, 1);
  EXPECT_FALSE(bool(a));
}

TEST(RefCounted, ReleaseAndReadopt) {
  g_destroyed = 0;
  scoped_refptr<Node> a = WTF::MakeRefCounted<Node>(9);
  Node* raw = a.release();  // 计数仍为 1，所有权转为手动管理
  EXPECT_FALSE(bool(a));
  EXPECT_EQ(g_destroyed, 0);
  raw->Release();
  EXPECT_EQ(g_destroyed, 1);
}

TEST(RefCounted, UpcastDestroysViaVirtualDtor) {
  g_destroyed = 0;
  {
    scoped_refptr<Base> base = WTF::MakeRefCounted<Derived>();
    scoped_refptr<Base> copy(base);
    EXPECT_TRUE(copy == base);
  }
  EXPECT_EQ(g_destroyed, 2);  // ~Derived + ~Base
}

#if WTF_DCHECK_IS_ON
TEST(RefCounted, AdoptionRequired) {
  // 未经 AdoptRef 就被 scoped_refptr 引用：DCHECK 失败
  Node* leaked = new Node(1);
  EXPECT_CHECK_DEATH(scoped_refptr<Node> p(leaked));
  // 为避免泄漏，正确领养后释放
  scoped_refptr<Node> adopted = WTF::AdoptRef(leaked);
}
#endif

namespace {
std::atomic<int> g_ts_destroyed{0};
class Shared : public ThreadSafeRefCounted<Shared> {
 public:
  ~Shared() { ++g_ts_destroyed; }
};
}  // namespace

TEST(ThreadSafeRefCounted, ConcurrentRefs) {
  g_ts_destroyed = 0;
  scoped_refptr<Shared> obj = WTF::MakeRefCounted<Shared>();
  std::vector<std::thread> threads;
  for (int i = 0; i < 4; ++i) {
    threads.emplace_back([obj] {  // 每个线程按值捕获一个引用
      for (int j = 0; j < 10000; ++j) {
        scoped_refptr<Shared> local = obj;
        (void)local;
      }
    });
  }
  for (auto& t : threads)
    t.join();
  EXPECT_TRUE(obj->HasOneRef());
  obj = nullptr;
  EXPECT_EQ(g_ts_destroyed.load(), 1);
}

namespace {
class Target {
 public:
  int value = 3;
  WeakPtr<Target> GetWeakPtr() { return weak_factory_.GetWeakPtr(); }
  void Invalidate() { weak_factory_.InvalidateWeakPtrs(); }
  bool HasWeakPtrs() const { return weak_factory_.HasWeakPtrs(); }

 private:
  WeakPtrFactory<Target> weak_factory_{this};
};
}  // namespace

TEST(WeakPtr, InvalidatedOnDestruction) {
  WeakPtr<Target> weak;
  EXPECT_FALSE(bool(weak));
  {
    Target target;
    weak = target.GetWeakPtr();
    EXPECT_TRUE(target.HasWeakPtrs());
    ASSERT_TRUE(bool(weak));
    EXPECT_EQ(weak->value, 3);
  }
  EXPECT_FALSE(bool(weak));
  EXPECT_TRUE(weak.get() == nullptr);
  EXPECT_CHECK_DEATH((void)weak->value);
}

TEST(WeakPtr, ExplicitInvalidate) {
  Target target;
  WeakPtr<Target> w1 = target.GetWeakPtr();
  target.Invalidate();
  EXPECT_FALSE(bool(w1));
  WeakPtr<Target> w2 = target.GetWeakPtr();  // 新的 WeakPtr 有效
  EXPECT_TRUE(bool(w2));
  EXPECT_FALSE(bool(w1));
  w2.reset();
  EXPECT_FALSE(target.HasWeakPtrs());
}
