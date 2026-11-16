#include "math/PhRandom.hpp"

#include <gtest/gtest.h>

TEST(PhRandomTest, FloatInRange) {
  for (int i = 0; i < 1000; ++i) {
    float v = PhRandom::randFloat(-1.f, 1.f);
    EXPECT_GE(v, -1.f);
    EXPECT_LT(v, 1.f);
  }
}

TEST(PhRandomTest, DoubleInRange) {
  for (int i = 0; i < 1000; ++i) {
    double v = PhRandom::randDouble(0.0, 10.0);
    EXPECT_GE(v, 0.0);
    EXPECT_LT(v, 10.0);
  }
}

TEST(PhRandomTest, IntInRange) {
  for (int i = 0; i < 1000; ++i) {
    int v = PhRandom::randInt(0, 9);
    EXPECT_GE(v, 0);
    EXPECT_LE(v, 9);
  }
}

TEST(PhRandomTest, Rand01Float) {
  for (int i = 0; i < 1000; ++i) {
    float v = PhRandom::rand01<float>();
    EXPECT_GE(v, 0.f);
    EXPECT_LT(v, 1.f);
  }
}

TEST(PhRandomTest, Rand01Double) {
  for (int i = 0; i < 1000; ++i) {
    double v = PhRandom::rand01<double>();
    EXPECT_GE(v, 0.0);
    EXPECT_LT(v, 1.0);
  }
}

TEST(PhRandomTest, SeedProducesDeterministicResults) {
  PhRandom::setSeed(42);
  float a = PhRandom::randFloat();
  float b = PhRandom::randFloat();

  PhRandom::setSeed(42);
  EXPECT_EQ(PhRandom::randFloat(), a);
  EXPECT_EQ(PhRandom::randFloat(), b);
}

TEST(PhRandomTest, BoolDistribution) {
  int trueCount = 0;
  const int N = 10000;
  for (int i = 0; i < N; ++i) {
    if (PhRandom::randBool())
      ++trueCount;
  }
  // Expect roughly 50% true within 5% margin
  EXPECT_GT(trueCount, N * 0.45);
  EXPECT_LT(trueCount, N * 0.55);
}
