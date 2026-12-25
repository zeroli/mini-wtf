#include <cstdint>
#include <limits>

#include "check_helper.h"
#include "mini_test.h"
#include "wtf/assertions.h"
#include "wtf/checked_numeric.h"
#include "wtf/math_extras.h"
#include "wtf/std_lib_extras.h"
#include "wtf/type_traits.h"

TEST(Assertions, CheckPassesAndFails) {
  CHECK(1 + 1 == 2);
  EXPECT_CHECK_DEATH(CHECK(1 == 2));
  EXPECT_CHECK_DEATH(CHECK_LT(3, 2));
  EXPECT_CHECK_DEATH(NOTREACHED());
}

TEST(Assertions, DcheckDoesNotEvaluateWhenOff) {
  int evaluated = 0;
  auto touch = [&] {
    ++evaluated;
    return true;
  };
  DCHECK(touch());
#if WTF_DCHECK_IS_ON
  EXPECT_EQ(evaluated, 1);
  EXPECT_CHECK_DEATH(DCHECK(false));
#else
  EXPECT_EQ(evaluated, 0);
#endif
}

TEST(MathExtras, PowerOfTwo) {
  EXPECT_FALSE(WTF::IsPowerOfTwo(0u));
  EXPECT_TRUE(WTF::IsPowerOfTwo(1u));
  EXPECT_TRUE(WTF::IsPowerOfTwo(64u));
  EXPECT_FALSE(WTF::IsPowerOfTwo(65u));
  EXPECT_EQ(WTF::RoundUpToPowerOfTwo(0u), 1u);
  EXPECT_EQ(WTF::RoundUpToPowerOfTwo(1u), 1u);
  EXPECT_EQ(WTF::RoundUpToPowerOfTwo(17u), 32u);
  EXPECT_EQ(WTF::RoundUpToPowerOfTwo(32u), 32u);
  EXPECT_EQ(WTF::RoundUpToPowerOfTwo(uint64_t{1} << 40 | 1),
            uint64_t{1} << 41);
  static_assert(WTF::RoundUpToPowerOfTwo(5u) == 8u, "constexpr");
}

TEST(MathExtras, BitCounting) {
  EXPECT_EQ(WTF::CountLeadingZeroBits(uint32_t{1}), 31);
  EXPECT_EQ(WTF::CountLeadingZeroBits(uint8_t{1}), 7);
  EXPECT_EQ(WTF::CountLeadingZeroBits(uint64_t{0}), 64);
  EXPECT_EQ(WTF::CountTrailingZeroBits(uint32_t{8}), 3);
  EXPECT_EQ(WTF::CountSetBits(uint32_t{0xF0F0}), 8);
  EXPECT_EQ(WTF::Log2Floor(1u), 0);
  EXPECT_EQ(WTF::Log2Floor(1023u), 9);
  EXPECT_EQ(WTF::Log2Floor(1024u), 10);
}

TEST(MathExtras, Align) {
  EXPECT_EQ(WTF::AlignUp(0, 16), 0u);
  EXPECT_EQ(WTF::AlignUp(1, 16), 16u);
  EXPECT_EQ(WTF::AlignUp(16, 16), 16u);
  EXPECT_EQ(WTF::AlignDown(31, 16), 16u);
}

TEST(MathExtras, ClampTo) {
  EXPECT_EQ(ClampTo<int>(1e20), std::numeric_limits<int>::max());
  EXPECT_EQ(ClampTo<int>(-1e20), std::numeric_limits<int>::min());
  EXPECT_EQ(ClampTo<int>(std::numeric_limits<double>::quiet_NaN()), 0);
  EXPECT_EQ(ClampTo<int>(3.7), 3);
  EXPECT_EQ(ClampTo<unsigned>(-5), 0u);
  EXPECT_EQ(ClampTo<unsigned>(5), 5u);
  EXPECT_EQ(ClampTo<int>(uint64_t{1} << 40), std::numeric_limits<int>::max());
  EXPECT_EQ(ClampTo<uint8_t>(300), uint8_t{255});
  EXPECT_EQ(ClampTo<int>(50, 0, 10), 10);
}

TEST(CheckedNumeric, DetectsOverflow) {
  CheckedNumeric<uint32_t> a = 0xFFFFFFFFu;
  a += 1u;
  EXPECT_FALSE(a.IsValid());
  EXPECT_EQ(a.ValueOrDefault(7u), 7u);
  EXPECT_CHECK_DEATH(a.ValueOrDie());

  CheckedNumeric<size_t> bytes = size_t{1} << 62;
  bytes *= 8;
  EXPECT_FALSE(bytes.IsValid());

  // 一旦无效，后续运算保持无效
  bytes -= bytes;
  EXPECT_FALSE(bytes.IsValid());
}

TEST(CheckedNumeric, ValidArithmeticAndConversion) {
  CheckedNumeric<int> x = 10;
  x = x * 3 - 5;
  x /= 5;
  EXPECT_TRUE(x.IsValid());
  EXPECT_EQ(x.ValueOrDie(), 5);

  CheckedNumeric<int> div0 = 1;
  div0 /= 0;
  EXPECT_FALSE(div0.IsValid());

  CheckedNumeric<int> min = std::numeric_limits<int>::min();
  min /= -1;
  EXPECT_FALSE(min.IsValid());

  CheckedNumeric<uint8_t> narrow(300);
  EXPECT_FALSE(narrow.IsValid());
  CheckedNumeric<unsigned> negative(-1);
  EXPECT_FALSE(negative.IsValid());

  uint8_t out = 0;
  EXPECT_FALSE(CheckedNumeric<int>(1000).AssignIfValid(&out));
  EXPECT_TRUE(CheckedNumeric<int>(200).AssignIfValid(&out));
  EXPECT_EQ(out, uint8_t{200});
}

namespace {
template <typename T>
struct Base {};
struct Derived : Base<int> {};

int g_static_ctor_count = 0;
struct Counted {
  explicit Counted(int v) : value(v) { ++g_static_ctor_count; }
  ~Counted() { ++g_static_ctor_count; }  // 不应被调用
  int value;
};
Counted& GetCounted() {
  DEFINE_STATIC_LOCAL(Counted, instance, (42));
  return instance;
}
}  // namespace

TEST(TypeTraits, Basics) {
  EXPECT_TRUE((WTF::IsSubclassOfTemplate<Derived, Base>::value));
  EXPECT_FALSE((WTF::IsSubclassOfTemplate<int, Base>::value));
  EXPECT_TRUE((WTF::IsSpecializationOf<Base<char>, Base>::value));
  EXPECT_TRUE((WTF::IsAnyOf<int, char, int>));
  EXPECT_FALSE((WTF::IsAnyOf<long, char, int>));
}

TEST(StdLibExtras, StaticLocalConstructedOnce) {
  EXPECT_EQ(GetCounted().value, 42);
  EXPECT_EQ(&GetCounted(), &GetCounted());
  EXPECT_EQ(g_static_ctor_count, 1);
}
