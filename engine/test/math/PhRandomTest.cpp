#include "math/PhRandom.hpp"

#include <regex>
#include <string>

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

TEST(PhRandomTest, AnIdIsAVersion4Uuid) {
  const std::regex uuid(
      "[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}");
  for (int i = 0; i < 1000; ++i)
    EXPECT_TRUE(std::regex_match(PhRandom::randId(), uuid));
}

// Seeding is for repeating a sequence of numbers; objects made meanwhile must
// not get the ids of the last time.
TEST(PhRandomTest, ASeedDoesNotRepeatTheIds) {
  PhRandom::setSeed(42);
  const std::string first = PhRandom::randId();
  PhRandom::setSeed(42);
  EXPECT_NE(PhRandom::randId(), first);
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
