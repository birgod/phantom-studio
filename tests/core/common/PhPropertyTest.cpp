#include <PhProperty.hpp>
#include <gtest/gtest.h>

TEST(PhPropertyTest, BasicTypes) {
  PhProperty prop(42);
  EXPECT_EQ(prop.getValue<int>(), 42);
  EXPECT_TRUE(prop.isInt());
}
