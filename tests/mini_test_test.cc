// 测试框架自身的冒烟测试。
#include "mini_test.h"

#include "wtf/wtf.h"

TEST(MiniTest, BasicAssertions) {
  EXPECT_EQ(1 + 1, 2);
  EXPECT_NE(1, 2);
  EXPECT_LT(1, 2);
  EXPECT_TRUE(true);
  EXPECT_FALSE(false);
  ASSERT_GE(3, 3);
}

TEST(MiniTest, LibraryLinked) {
  EXPECT_EQ(std::string(WTF::Version()), std::string("mini-wtf 0.1"));
}
