// functional：OnceCallback / RepeatingCallback 与 BindOnce / BindRepeating
// （对应 Chromium base/functional/{callback,bind,bind_internal}.h，Blink 的 WTF::BindOnce 是其包装）。
//
// 与 std::function 相比，这套设计把"所有权与生命周期"写进了类型：
//
//   OnceCallback<R(Args...)>       只能运行一次，move-only，必须 std::move(cb).Run(...)；
//                                  运行时绑定参数被 move 给目标函数（可绑定 unique_ptr 等）。
//   RepeatingCallback<R(Args...)>  可多次运行、可拷贝；拷贝只是给共享的 BindState 加引用计数。
//
// 绑定的接收者（成员函数的 this）必须显式声明生命周期：
//   Unretained(p)     不持有，调用者保证回调运行时 p 还活着；
//   RetainedRef(p)    持有一个引用（p 必须是引用计数对象）；
//   Owned(p)          回调拥有 p，回调销毁时 delete p；
//   WeakPtr<T>        对象销毁后调用被安全跳过（要求返回 void）；
//   scoped_refptr<T>  持有一个引用。
// 直接传裸指针会在编译期报错——生命周期问题是浏览器 UAF 漏洞的主要来源。
//
// 内部结构（与 Chromium 相同）：
//
//   OnceCallback / RepeatingCallback        （只有一个指针大小）
//        └─ scoped_refptr<BindStateBase>
//              BindStateBase:   引用计数 + polymorphic_invoke_ + destructor_ + 取消查询函数指针
//              BindState<F, Bound...>: functor_ + std::tuple<Bound...>   （一次 FastMalloc 分配）
//
// BindStateBase 没有虚函数：类型擦除靠在构造时存入的几个"普通函数指针"完成，
// 它们由模板 Invoker<...>::Run / RunOnce、BindState::Destroy 实例化而来。
// 这样做省去 vtable 指针、也让 polymorphic_invoke_ 可以直接带上正确的参数签名。
#ifndef WTF_FUNCTIONAL_H_
#define WTF_FUNCTIONAL_H_

#include <cstddef>
#include <memory>
#include <tuple>
#include <type_traits>
#include <utility>

#include "wtf/allocator/allocator.h"
#include "wtf/assertions.h"
#include "wtf/ref_counted.h"
#include "wtf/weak_ptr.h"

namespace WTF {

template <typename Signature>
class OnceCallback;
template <typename Signature>
class RepeatingCallback;

// ---------------------------------------------------------------------------
// 接收者 / 参数包装器
// ---------------------------------------------------------------------------

template <typename T>
class UnretainedWrapper {
 public:
  explicit UnretainedWrapper(T* ptr) : ptr_(ptr) {}
  T* get() const { return ptr_; }

 private:
  T* ptr_;
};

template <typename T>
class RetainedRefWrapper {
 public:
  explicit RetainedRefWrapper(T* ptr) : ptr_(ptr) {}
  explicit RetainedRefWrapper(scoped_refptr<T> ptr) : ptr_(std::move(ptr)) {}
  T* get() const { return ptr_.get(); }

 private:
  scoped_refptr<T> ptr_;
};

template <typename T>
class OwnedWrapper {
 public:
  explicit OwnedWrapper(std::unique_ptr<T> ptr) : ptr_(std::move(ptr)) {}
  T* get() const { return ptr_.get(); }

 private:
  std::unique_ptr<T> ptr_;
};

template <typename T>
UnretainedWrapper<T> Unretained(T* ptr) {
  return UnretainedWrapper<T>(ptr);
}
template <typename T>
RetainedRefWrapper<T> RetainedRef(T* ptr) {
  return RetainedRefWrapper<T>(ptr);
}
template <typename T>
RetainedRefWrapper<T> RetainedRef(scoped_refptr<T> ptr) {
  return RetainedRefWrapper<T>(std::move(ptr));
}
template <typename T>
OwnedWrapper<T> Owned(T* ptr) {
  return OwnedWrapper<T>(std::unique_ptr<T>(ptr));
}
template <typename T>
OwnedWrapper<T> Owned(std::unique_ptr<T> ptr) {
  return OwnedWrapper<T>(std::move(ptr));
}

namespace internal {

// ---------------------------------------------------------------------------
// 类型列表工具：从函数签名中切掉已绑定的前 N 个参数
// ---------------------------------------------------------------------------

template <typename... Ts>
struct TypeList {};

template <size_t n, typename List>
struct DropTypeListItem;
template <size_t n, typename T, typename... Ts>
struct DropTypeListItem<n, TypeList<T, Ts...>> : DropTypeListItem<n - 1, TypeList<Ts...>> {};
template <typename T, typename... Ts>
struct DropTypeListItem<0, TypeList<T, Ts...>> {
  using Type = TypeList<T, Ts...>;
};
template <>
struct DropTypeListItem<0, TypeList<>> {
  using Type = TypeList<>;
};

template <size_t n, typename List, typename Accum = TypeList<>>
struct TakeTypeListItem;
template <size_t n, typename T, typename... Ts, typename... As>
struct TakeTypeListItem<n, TypeList<T, Ts...>, TypeList<As...>>
    : TakeTypeListItem<n - 1, TypeList<Ts...>, TypeList<As..., T>> {};
template <typename T, typename... Ts, typename... As>
struct TakeTypeListItem<0, TypeList<T, Ts...>, TypeList<As...>> {
  using Type = TypeList<As...>;
};
template <typename... As>
struct TakeTypeListItem<0, TypeList<>, TypeList<As...>> {
  using Type = TypeList<As...>;
};

template <typename R, typename List>
struct MakeFunctionType;
template <typename R, typename... Args>
struct MakeFunctionType<R, TypeList<Args...>> {
  using Type = R(Args...);
};

template <typename Signature>
struct ExtractArgs;
template <typename R, typename... Args>
struct ExtractArgs<R(Args...)> {
  using ReturnType = R;
  using Args_ = TypeList<Args...>;
  static constexpr size_t kArity = sizeof...(Args);
};

template <typename T>
struct FirstOrVoid {
  using Type = void;
};
template <typename T, typename... Ts>
struct FirstOrVoid<TypeList<T, Ts...>> {
  using Type = T;
};

// 参数在 Run() → Invoker 之间的传递方式：标量按值，其余按右值引用（避免多次拷贝）。
template <typename T>
using PassingType = std::conditional_t<std::is_scalar_v<T>, T, T&&>;

template <typename T>
struct IsWeakPtr : std::false_type {};
template <typename T>
struct IsWeakPtr<WeakPtr<T>> : std::true_type {};

template <typename T, typename = void>
struct IsRefCountedType : std::false_type {};
template <typename T>
struct IsRefCountedType<T, std::void_t<decltype(std::declval<T*>()->AddRef()),
                                       decltype(std::declval<T*>()->Release())>>
    : std::true_type {};

template <typename T>
struct IsRawPtrToRefCounted : std::false_type {};
template <typename T>
struct IsRawPtrToRefCounted<T*> : IsRefCountedType<std::remove_cv_t<T>> {};

template <typename T>
struct IsNonConstLvalueRef
    : std::bool_constant<std::is_lvalue_reference_v<T> &&
                         !std::is_const_v<std::remove_reference_t<T>>> {};

template <typename List>
struct AnyNonConstLvalueRef;
template <typename... Ts>
struct AnyNonConstLvalueRef<TypeList<Ts...>> : std::disjunction<IsNonConstLvalueRef<Ts>...> {};

// ---------------------------------------------------------------------------
// FunctorTraits：把各种可调用对象统一成"RunType + Invoke"
// ---------------------------------------------------------------------------

template <typename T, typename = void>
struct IsCallableObject : std::false_type {};
template <typename T>
struct IsCallableObject<T, std::void_t<decltype(&T::operator())>> : std::is_class<T> {};

template <typename Method>
struct ExtractCallableRunType;
template <typename R, typename C, typename... Args>
struct ExtractCallableRunType<R (C::*)(Args...) const> {
  using Type = R(Args...);
};
template <typename R, typename C, typename... Args>
struct ExtractCallableRunType<R (C::*)(Args...) const noexcept> {
  using Type = R(Args...);
};

template <typename Functor, typename = void>
struct FunctorTraits;

// 普通函数指针
template <typename R, typename... Args>
struct FunctorTraits<R (*)(Args...)> {
  using RunType = R(Args...);
  static constexpr bool kIsMethod = false;
  static constexpr bool kIsCallback = false;
  template <typename F, typename... RunArgs>
  static R Invoke(F function, RunArgs&&... args) {
    return function(std::forward<RunArgs>(args)...);
  }
};
template <typename R, typename... Args>
struct FunctorTraits<R (*)(Args...) noexcept> : FunctorTraits<R (*)(Args...)> {};

// 成员函数指针：RunType 的第一个参数是接收者
template <typename R, typename C, typename... Args>
struct FunctorTraits<R (C::*)(Args...)> {
  using RunType = R(C*, Args...);
  static constexpr bool kIsMethod = true;
  static constexpr bool kIsCallback = false;
  template <typename Method, typename Receiver, typename... RunArgs>
  static R Invoke(Method method, Receiver&& receiver, RunArgs&&... args) {
    // receiver 可能是 T* / scoped_refptr<T> / WeakPtr<T>，统一用 operator*
    return ((*receiver).*method)(std::forward<RunArgs>(args)...);
  }
};
template <typename R, typename C, typename... Args>
struct FunctorTraits<R (C::*)(Args...) const> : FunctorTraits<R (C::*)(Args...)> {
  using RunType = R(const C*, Args...);
};
template <typename R, typename C, typename... Args>
struct FunctorTraits<R (C::*)(Args...) noexcept> : FunctorTraits<R (C::*)(Args...)> {};
template <typename R, typename C, typename... Args>
struct FunctorTraits<R (C::*)(Args...) const noexcept> : FunctorTraits<R (C::*)(Args...) const> {};

// 无捕获 lambda / 空函数对象
template <typename F>
struct FunctorTraits<F, std::enable_if_t<IsCallableObject<F>::value>> {
  static_assert(std::is_empty_v<F>,
                "不允许绑定有捕获的 lambda 或有状态的函数对象：请把状态作为绑定参数显式传入，"
                "让其生命周期在 Bind 调用处一目了然");
  using RunType = typename ExtractCallableRunType<decltype(&F::operator())>::Type;
  static constexpr bool kIsMethod = false;
  static constexpr bool kIsCallback = false;
  template <typename Fn, typename... RunArgs>
  static decltype(auto) Invoke(Fn&& functor, RunArgs&&... args) {
    return std::forward<Fn>(functor)(std::forward<RunArgs>(args)...);
  }
};

// 回调本身也可以作为 functor 再次绑定（部分应用 / currying）
template <typename R, typename... Args>
struct FunctorTraits<OnceCallback<R(Args...)>> {
  using RunType = R(Args...);
  static constexpr bool kIsMethod = false;
  static constexpr bool kIsCallback = true;
  static constexpr bool kIsOnce = true;
  template <typename Cb, typename... RunArgs>
  static R Invoke(Cb&& callback, RunArgs&&... args) {
    return std::forward<Cb>(callback).Run(std::forward<RunArgs>(args)...);
  }
};
template <typename R, typename... Args>
struct FunctorTraits<RepeatingCallback<R(Args...)>> : FunctorTraits<OnceCallback<R(Args...)>> {
  static constexpr bool kIsOnce = false;
};

// ---------------------------------------------------------------------------
// 运行时解包：把存储类型（包装器）还原成传给目标函数的值
// ---------------------------------------------------------------------------

template <typename T>
struct BindUnwrapTraits {
  template <typename U>
  static U&& Unwrap(U&& value) {
    return std::forward<U>(value);
  }
};
template <typename T>
struct BindUnwrapTraits<UnretainedWrapper<T>> {
  static T* Unwrap(const UnretainedWrapper<T>& w) { return w.get(); }
};
template <typename T>
struct BindUnwrapTraits<RetainedRefWrapper<T>> {
  static T* Unwrap(const RetainedRefWrapper<T>& w) { return w.get(); }
};
template <typename T>
struct BindUnwrapTraits<OwnedWrapper<T>> {
  static T* Unwrap(const OwnedWrapper<T>& w) { return w.get(); }
};

template <typename T>
decltype(auto) Unwrap(T&& value) {
  return BindUnwrapTraits<std::decay_t<T>>::Unwrap(std::forward<T>(value));
}

// ---------------------------------------------------------------------------
// BindStateBase / BindState
// ---------------------------------------------------------------------------

class BindStateBase;

struct BindStateBaseRefCountTraits {
  static void Destruct(const BindStateBase* bind_state);
};

class BindStateBase : public ThreadSafeRefCounted<BindStateBase, BindStateBaseRefCountTraits> {
 public:
  // 类型被擦除的函数指针。真实类型是 R(*)(BindStateBase*, PassingType<Args>...)，
  // 由 OnceCallback/RepeatingCallback 在 Run() 中 reinterpret_cast 回去。
  // 选择 void(*)() 是因为 C++ 保证函数指针之间往返转换是安全的。
  using InvokeFuncStorage = void (*)();

  BindStateBase(const BindStateBase&) = delete;
  BindStateBase& operator=(const BindStateBase&) = delete;

  bool IsCancelled() const { return is_cancelled_(this); }
  bool MaybeValid() const { return maybe_valid_(this); }
  InvokeFuncStorage polymorphic_invoke() const { return polymorphic_invoke_; }

 protected:
  BindStateBase(InvokeFuncStorage polymorphic_invoke,
                void (*destructor)(const BindStateBase*),
                bool (*is_cancelled)(const BindStateBase*),
                bool (*maybe_valid)(const BindStateBase*))
      : polymorphic_invoke_(polymorphic_invoke),
        destructor_(destructor),
        is_cancelled_(is_cancelled),
        maybe_valid_(maybe_valid) {}
  ~BindStateBase() = default;

 private:
  friend struct BindStateBaseRefCountTraits;

  InvokeFuncStorage polymorphic_invoke_;
  void (*destructor_)(const BindStateBase*);  // 代替虚析构函数
  bool (*is_cancelled_)(const BindStateBase*);
  bool (*maybe_valid_)(const BindStateBase*);
};

inline void BindStateBaseRefCountTraits::Destruct(const BindStateBase* bind_state) {
  bind_state->destructor_(bind_state);
}

template <typename Functor, typename... BoundArgs>
class BindState final : public BindStateBase {
  USING_FAST_MALLOC(BindState);

 public:
  // 成员函数 + 第一个绑定参数是 WeakPtr：对象销毁后回调即"已取消"
  static constexpr bool kIsWeakMethod =
      FunctorTraits<Functor>::kIsMethod &&
      IsWeakPtr<typename FirstOrVoid<TypeList<BoundArgs...>>::Type>::value;

  template <typename F, typename... Args>
  BindState(InvokeFuncStorage invoke, F&& functor, Args&&... bound_args)
      : BindStateBase(invoke, &Destroy, &IsCancelledImpl, &MaybeValidImpl),
        functor_(std::forward<F>(functor)),
        bound_args_(std::forward<Args>(bound_args)...) {}

  Functor functor_;
  std::tuple<BoundArgs...> bound_args_;

 private:
  ~BindState() = default;

  static void Destroy(const BindStateBase* self) { delete static_cast<const BindState*>(self); }
  static bool IsCancelledImpl(const BindStateBase* self) {
    if constexpr (kIsWeakMethod)
      return !std::get<0>(static_cast<const BindState*>(self)->bound_args_);
    else
      return false;
  }
  static bool MaybeValidImpl(const BindStateBase* self) {
    if constexpr (kIsWeakMethod)
      return std::get<0>(static_cast<const BindState*>(self)->bound_args_).MaybeValid();
    else
      return true;
  }
};

// ---------------------------------------------------------------------------
// Invoker：把 "BindState 中的 functor + 绑定参数" 与 "Run() 传入的未绑定参数" 拼起来调用
// ---------------------------------------------------------------------------

template <typename StorageType, typename UnboundRunType>
struct Invoker;

template <typename StorageType, typename R, typename... UnboundArgs>
struct Invoker<StorageType, R(UnboundArgs...)> {
  static constexpr size_t kNumBound = std::tuple_size_v<decltype(StorageType::bound_args_)>;

  // OnceCallback 使用：functor 与绑定参数都被 move 出去（只会运行一次）。
  static R RunOnce(BindStateBase* base, PassingType<UnboundArgs>... unbound_args) {
    auto* storage = static_cast<StorageType*>(base);
    return RunImpl(std::move(storage->functor_), std::move(storage->bound_args_),
                   std::make_index_sequence<kNumBound>(),
                   std::forward<UnboundArgs>(unbound_args)...);
  }

  // RepeatingCallback 使用：以 const 左值传递，BindState 保持不变以便下次运行。
  static R Run(BindStateBase* base, PassingType<UnboundArgs>... unbound_args) {
    const auto* storage = static_cast<const StorageType*>(base);
    return RunImpl(storage->functor_, storage->bound_args_,
                   std::make_index_sequence<kNumBound>(),
                   std::forward<UnboundArgs>(unbound_args)...);
  }

 private:
  template <typename Functor, typename BoundTuple, size_t... I>
  static R RunImpl(Functor&& functor, BoundTuple&& bound, std::index_sequence<I...>,
                   PassingType<UnboundArgs>... unbound_args) {
    using Traits = FunctorTraits<std::decay_t<Functor>>;
    if constexpr (StorageType::kIsWeakMethod) {
      // 弱接收者已失效：静默跳过（返回类型已在 Bind 时断言为 void）
      if (!std::get<0>(bound))
        return;
    }
    return Traits::Invoke(std::forward<Functor>(functor),
                          Unwrap(std::get<I>(std::forward<BoundTuple>(bound)))...,
                          std::forward<UnboundArgs>(unbound_args)...);
  }
};

// ---------------------------------------------------------------------------
// CallbackBase：两种回调共有的部分——只有一个 scoped_refptr<BindStateBase>
// ---------------------------------------------------------------------------

class CallbackBase {
 public:
  bool is_null() const { return !bind_state_; }
  explicit operator bool() const { return !is_null(); }
  void Reset() { bind_state_ = nullptr; }

  // 若回调绑定在已失效的 WeakPtr 上则为 true（运行它将什么都不做）。必须在绑定线程调用。
  bool IsCancelled() const {
    DCHECK(bind_state_);
    return bind_state_->IsCancelled();
  }
  // 不检查线程的"可能仍有效"。为 false 时一定已取消；为 true 时不保证。
  bool MaybeValid() const {
    DCHECK(bind_state_);
    return bind_state_->MaybeValid();
  }

 protected:
  CallbackBase() = default;
  explicit CallbackBase(scoped_refptr<BindStateBase> bind_state)
      : bind_state_(std::move(bind_state)) {}

  scoped_refptr<BindStateBase> bind_state_;
};

}  // namespace internal

// ---------------------------------------------------------------------------
// OnceCallback
// ---------------------------------------------------------------------------

template <typename R, typename... Args>
class OnceCallback<R(Args...)> : public internal::CallbackBase {
 public:
  using RunType = R(Args...);
  using PolymorphicInvoke = R (*)(internal::BindStateBase*, internal::PassingType<Args>...);

  constexpr OnceCallback() = default;
  OnceCallback(std::nullptr_t) = delete;
  explicit OnceCallback(scoped_refptr<internal::BindStateBase> bind_state)
      : CallbackBase(std::move(bind_state)) {}

  OnceCallback(const OnceCallback&) = delete;
  OnceCallback& operator=(const OnceCallback&) = delete;
  OnceCallback(OnceCallback&&) noexcept = default;
  OnceCallback& operator=(OnceCallback&&) noexcept = default;

  // RepeatingCallback 可以隐式转换为 OnceCallback（反之不行）。
  OnceCallback(RepeatingCallback<RunType> other)  // NOLINT
      : CallbackBase(std::move(other.bind_state_)) {}

  // 只能在右值上运行：std::move(cb).Run(...)。运行后 cb 变为空，
  // 绑定状态（及其中的参数）在 Run 返回前被释放。
  R Run(Args... args) && {
    OnceCallback callback = std::move(*this);
    DCHECK(callback.bind_state_);
    auto invoke = reinterpret_cast<PolymorphicInvoke>(callback.bind_state_->polymorphic_invoke());
    return invoke(callback.bind_state_.get(), std::forward<Args>(args)...);
  }

  template <bool kFalse = false>
  R Run(Args... args) const& {
    static_assert(kFalse, "OnceCallback::Run() 只能在右值上调用：std::move(callback).Run(...)");
  }

  // 链式组合：先运行 *this，再把其返回值交给 then。
  template <typename ThenR, typename... ThenArgs>
  OnceCallback<ThenR(Args...)> Then(OnceCallback<ThenR(ThenArgs...)> then) &&;

 private:
  template <typename ThenR, typename... ThenArgs>
  static ThenR ThenHelper(OnceCallback first, OnceCallback<ThenR(ThenArgs...)> then, Args... args);
};

// ---------------------------------------------------------------------------
// RepeatingCallback
// ---------------------------------------------------------------------------

template <typename R, typename... Args>
class RepeatingCallback<R(Args...)> : public internal::CallbackBase {
 public:
  using RunType = R(Args...);
  using PolymorphicInvoke = R (*)(internal::BindStateBase*, internal::PassingType<Args>...);

  constexpr RepeatingCallback() = default;
  RepeatingCallback(std::nullptr_t) = delete;
  explicit RepeatingCallback(scoped_refptr<internal::BindStateBase> bind_state)
      : CallbackBase(std::move(bind_state)) {}

  R Run(Args... args) const {
    // 先持有一个引用：回调运行过程中可能把"自己"销毁（例如对象在回调中 Reset 成员回调）。
    scoped_refptr<internal::BindStateBase> bind_state = bind_state_;
    DCHECK(bind_state);
    auto invoke = reinterpret_cast<PolymorphicInvoke>(bind_state->polymorphic_invoke());
    return invoke(bind_state.get(), std::forward<Args>(args)...);
  }

  // 拷贝共享同一个 BindState，因此可以比较是否"同一个回调"。
  bool operator==(const RepeatingCallback& other) const { return bind_state_ == other.bind_state_; }
  bool operator!=(const RepeatingCallback& other) const { return !(*this == other); }

 private:
  template <typename>
  friend class OnceCallback;
};

// ---------------------------------------------------------------------------
// BindOnce / BindRepeating
// ---------------------------------------------------------------------------

namespace internal {

template <bool kIsOnce, typename Functor, typename... Args>
auto BindImpl(Functor&& functor, Args&&... args) {
  using F = std::decay_t<Functor>;
  using Traits = FunctorTraits<F>;
  using RunType = typename Traits::RunType;
  using ReturnType = typename ExtractArgs<RunType>::ReturnType;
  using Params = typename ExtractArgs<RunType>::Args_;
  constexpr size_t kNumBound = sizeof...(Args);

  static_assert(kNumBound <= ExtractArgs<RunType>::kArity, "绑定参数比函数参数还多");
  static_assert(!AnyNonConstLvalueRef<typename TakeTypeListItem<kNumBound, Params>::Type>::value,
                "绑定参数不能对应非 const 左值引用形参：绑定的是 BindState 内部的副本，"
                "修改它对调用方不可见，这几乎总是 bug");
  static_assert(!std::disjunction_v<IsRawPtrToRefCounted<std::decay_t<Args>>...>,
                "不要绑定指向引用计数对象的裸指针：请用 RetainedRef(p) 或 scoped_refptr 持有它");
  if constexpr (Traits::kIsCallback) {
    static_assert(kIsOnce || !Traits::kIsOnce, "不能用 BindRepeating 绑定 OnceCallback");
  }

  using BoundTypes = TypeList<std::decay_t<Args>...>;
  using Receiver = typename FirstOrVoid<BoundTypes>::Type;
  if constexpr (Traits::kIsMethod) {
    static_assert(kNumBound >= 1, "绑定成员函数时，第一个绑定参数必须是接收者");
    static_assert(!std::is_pointer_v<Receiver>,
                  "接收者不能是裸指针：请用 Unretained(p) / RetainedRef(p) / WeakPtr / "
                  "scoped_refptr 显式声明它的生命周期");
    static_assert(!IsWeakPtr<Receiver>::value || std::is_void_v<ReturnType>,
                  "绑定到 WeakPtr 的方法必须返回 void：对象销毁后调用被跳过，无法给出返回值");
  }

  using StorageType = BindState<F, std::decay_t<Args>...>;
  using UnboundRunType =
      typename MakeFunctionType<ReturnType, typename DropTypeListItem<kNumBound, Params>::Type>::Type;
  using InvokerType = Invoker<StorageType, UnboundRunType>;
  using CallbackType =
      std::conditional_t<kIsOnce, OnceCallback<UnboundRunType>, RepeatingCallback<UnboundRunType>>;

  if constexpr (std::is_pointer_v<F> || std::is_member_function_pointer_v<F>) {
    DCHECK(functor);
  } else if constexpr (Traits::kIsCallback) {
    DCHECK(!functor.is_null());
  }

  // 只实例化需要的那一个：RunOnce 会 move 绑定参数，Run 以 const 左值传递；
  // 若两者都实例化，move-only 的绑定参数（unique_ptr、OnceCallback）在 Run 中会编译失败。
  typename CallbackType::PolymorphicInvoke invoke;
  if constexpr (kIsOnce)
    invoke = &InvokerType::RunOnce;
  else
    invoke = &InvokerType::Run;
  return CallbackType(AdoptRef(new StorageType(
      reinterpret_cast<BindStateBase::InvokeFuncStorage>(invoke),
      std::forward<Functor>(functor), std::forward<Args>(args)...)));
}

}  // namespace internal

// 返回 OnceCallback<剩余参数的签名>。
template <typename Functor, typename... Args>
auto BindOnce(Functor&& functor, Args&&... args) {
  return internal::BindImpl<true>(std::forward<Functor>(functor), std::forward<Args>(args)...);
}

// 返回 RepeatingCallback<剩余参数的签名>。
template <typename Functor, typename... Args>
auto BindRepeating(Functor&& functor, Args&&... args) {
  return internal::BindImpl<false>(std::forward<Functor>(functor), std::forward<Args>(args)...);
}

// ---------------------------------------------------------------------------
// OnceCallback::Then
// ---------------------------------------------------------------------------

template <typename R, typename... Args>
template <typename ThenR, typename... ThenArgs>
OnceCallback<ThenR(Args...)> OnceCallback<R(Args...)>::Then(
    OnceCallback<ThenR(ThenArgs...)> then) && {
  static_assert(std::is_void_v<R> ? sizeof...(ThenArgs) == 0 : sizeof...(ThenArgs) == 1,
                "Then() 的回调参数必须恰好接收前一个回调的返回值");
  CHECK(!is_null());
  CHECK(!then.is_null());
  return BindOnce(&OnceCallback::ThenHelper<ThenR, ThenArgs...>, std::move(*this), std::move(then));
}

template <typename R, typename... Args>
template <typename ThenR, typename... ThenArgs>
ThenR OnceCallback<R(Args...)>::ThenHelper(OnceCallback first,
                                           OnceCallback<ThenR(ThenArgs...)> then,
                                           Args... args) {
  if constexpr (std::is_void_v<R>) {
    std::move(first).Run(std::forward<Args>(args)...);
    return std::move(then).Run();
  } else {
    return std::move(then).Run(std::move(first).Run(std::forward<Args>(args)...));
  }
}

}  // namespace WTF

using WTF::BindOnce;
using WTF::BindRepeating;
using WTF::OnceCallback;
using WTF::Owned;
using WTF::RepeatingCallback;
using WTF::RetainedRef;
using WTF::Unretained;

#endif  // WTF_FUNCTIONAL_H_
