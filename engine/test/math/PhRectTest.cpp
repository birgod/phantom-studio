#include <math/PhRect.hpp>

#include <gtest/gtest.h>

TEST(PhRectTest, Accessors) {
  PhRectf r(1.0f, 2.0f, 4.0f, 6.0f);
  EXPECT_FLOAT_EQ(r.x(), 1.0f);
  EXPECT_FLOAT_EQ(r.y(), 2.0f);
  EXPECT_FLOAT_EQ(r.width(), 4.0f);
  EXPECT_FLOAT_EQ(r.height(), 6.0f);
  EXPECT_FLOAT_EQ(r.area(), 24.0f);
  EXPECT_FLOAT_EQ(r.min().x(), 1.0f);
  EXPECT_FLOAT_EQ(r.max().x(), 5.0f);
  EXPECT_FLOAT_EQ(r.max().y(), 8.0f);
  EXPECT_FLOAT_EQ(r.center().x(), 3.0f);
  EXPECT_FLOAT_EQ(r.center().y(), 5.0f);
}

TEST(PhRectTest, FromMinMaxNormalizes) {
  PhRectf r =
      PhRectf::fromMinMax(PhVector2f(5.0f, 8.0f), PhVector2f(1.0f, 2.0f));
  EXPECT_FLOAT_EQ(r.x(), 1.0f);
  EXPECT_FLOAT_EQ(r.y(), 2.0f);
  EXPECT_FLOAT_EQ(r.width(), 4.0f);
  EXPECT_FLOAT_EQ(r.height(), 6.0f);
}

TEST(PhRectTest, Empty) {
  EXPECT_TRUE(PhRectf(0.0f, 0.0f, 0.0f, 5.0f).isEmpty());
  EXPECT_TRUE(PhRectf(0.0f, 0.0f, -1.0f, 5.0f).isEmpty());
  EXPECT_FALSE(PhRectf(0.0f, 0.0f, 1.0f, 5.0f).isEmpty());
}

TEST(PhRectTest, Contains) {
  PhRectf r(0.0f, 0.0f, 10.0f, 10.0f);
  EXPECT_TRUE(r.contains(PhVector2f(5.0f, 5.0f)));
  EXPECT_TRUE(r.contains(PhVector2f(0.0f, 0.0f)));   // inclusive edge
  EXPECT_TRUE(r.contains(PhVector2f(10.0f, 10.0f))); // inclusive edge
  EXPECT_FALSE(r.contains(PhVector2f(11.0f, 5.0f)));
  EXPECT_TRUE(r.contains(PhRectf(2.0f, 2.0f, 3.0f, 3.0f)));
  EXPECT_FALSE(r.contains(PhRectf(8.0f, 8.0f, 5.0f, 5.0f)));
}

TEST(PhRectTest, Intersects) {
  PhRectf a(0.0f, 0.0f, 10.0f, 10.0f);
  EXPECT_TRUE(a.intersects(PhRectf(5.0f, 5.0f, 10.0f, 10.0f)));
  EXPECT_FALSE(a.intersects(PhRectf(20.0f, 20.0f, 5.0f, 5.0f)));
  EXPECT_FALSE(a.intersects(PhRectf(10.0f, 0.0f, 5.0f, 5.0f))); // touching edge
}

TEST(PhRectTest, Intersected) {
  PhRectf a(0.0f, 0.0f, 10.0f, 10.0f);
  PhRectf i = a.intersected(PhRectf(5.0f, 5.0f, 10.0f, 10.0f));
  EXPECT_FLOAT_EQ(i.x(), 5.0f);
  EXPECT_FLOAT_EQ(i.y(), 5.0f);
  EXPECT_FLOAT_EQ(i.width(), 5.0f);
  EXPECT_FLOAT_EQ(i.height(), 5.0f);
  EXPECT_TRUE(a.intersected(PhRectf(20.0f, 20.0f, 5.0f, 5.0f)).isEmpty());
}

TEST(PhRectTest, Merged) {
  PhRectf m =
      PhRectf(0.0f, 0.0f, 2.0f, 2.0f).merged(PhRectf(4.0f, 4.0f, 2.0f, 2.0f));
  EXPECT_FLOAT_EQ(m.x(), 0.0f);
  EXPECT_FLOAT_EQ(m.y(), 0.0f);
  EXPECT_FLOAT_EQ(m.width(), 6.0f);
  EXPECT_FLOAT_EQ(m.height(), 6.0f);
}

TEST(PhRectTest, Expand) {
  PhRectf r(0.0f, 0.0f, 2.0f, 2.0f);
  r.expand(PhVector2f(-1.0f, 5.0f));
  EXPECT_FLOAT_EQ(r.x(), -1.0f);
  EXPECT_FLOAT_EQ(r.y(), 0.0f);
  EXPECT_FLOAT_EQ(r.max().x(), 2.0f);
  EXPECT_FLOAT_EQ(r.max().y(), 5.0f);
}

TEST(PhRectTest, Translated) {
  PhRectf r =
      PhRectf(1.0f, 1.0f, 2.0f, 2.0f).translated(PhVector2f(3.0f, 4.0f));
  EXPECT_FLOAT_EQ(r.x(), 4.0f);
  EXPECT_FLOAT_EQ(r.y(), 5.0f);
  EXPECT_FLOAT_EQ(r.width(), 2.0f);
}

TEST(PhRectTest, IntegerRect) {
  PhRecti r(0, 0, 4, 4);
  EXPECT_EQ(r.area(), 16);
  EXPECT_EQ(r.center().x(), 2);
  EXPECT_TRUE(r.contains(PhVector2i(2, 2)));
}

TEST(PhRectTest, Equality) {
  EXPECT_EQ(PhRectf(1.0f, 2.0f, 3.0f, 4.0f), PhRectf(1.0f, 2.0f, 3.0f, 4.0f));
  EXPECT_NE(PhRectf(1.0f, 2.0f, 3.0f, 4.0f), PhRectf(1.0f, 2.0f, 3.0f, 5.0f));
}
