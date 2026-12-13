#include "ai/PhMemoryVectorIndex.hpp"

#include "os/PhFilePath.hpp"
#include "PhTestDirectories.hpp"

#include <cstdio>

#include <gtest/gtest.h>

TEST(PhMemoryVectorIndex, SearchReturnsNearestByCosine) {
  PhMemoryVectorIndex index;
  index.add("x", "along x", {1.0f, 0.0f});
  index.add("y", "along y", {0.0f, 1.0f});
  index.add("xy", "diagonal", {1.0f, 1.0f});

  // Query close to x.
  auto hits = index.search({0.9f, 0.1f}, 2);
  ASSERT_EQ(hits.size(), 2u);
  EXPECT_EQ(hits[0].id, "x"); // nearest
  EXPECT_EQ(hits[0].text, "along x");
  EXPECT_GT(hits[0].score, hits[1].score);
  EXPECT_NEAR(hits[0].score, 1.0f, 0.02f);
}

TEST(PhMemoryVectorIndex, SkipsDimensionMismatchAndEmpty) {
  PhMemoryVectorIndex index;
  index.add("a", "two dims", {1.0f, 0.0f});
  index.add("b", "three dims", {1.0f, 0.0f, 0.0f});

  auto hits = index.search({1.0f, 0.0f}, 5);
  ASSERT_EQ(hits.size(), 1u); // the 3-dim record is skipped
  EXPECT_EQ(hits[0].id, "a");

  EXPECT_TRUE(index.search({}, 3).empty());
  EXPECT_TRUE(index.search({1.0f, 0.0f}, 0).empty());
}

TEST(PhMemoryVectorIndex, SaveLoadRoundTrip) {
  const std::string path = PhFilePath::toUtf8(phTestFile("index.bin"));

  PhMemoryVectorIndex src;
  src.add("a", "along x", {1.0f, 0.0f, 0.0f});
  src.add("b", "along y", {0.0f, 1.0f, 0.0f});
  src.add("empty", "no vector", {});
  ASSERT_TRUE(src.save(path));

  PhMemoryVectorIndex dst;
  dst.add("stale", "overwritten by load", {9.0f});
  ASSERT_TRUE(dst.load(path));
  EXPECT_EQ(dst.size(), 3u); // load replaces prior contents

  auto hits = dst.search({0.9f, 0.1f, 0.0f}, 1);
  ASSERT_EQ(hits.size(), 1u);
  EXPECT_EQ(hits[0].id, "a");
  EXPECT_EQ(hits[0].text, "along x");

  std::remove(path.c_str());
}

TEST(PhMemoryVectorIndex, LoadRejectsBadFileAndKeepsContents) {
  const std::string path = PhFilePath::toUtf8(phTestFile("bad.bin"));
  FILE *f = std::fopen(path.c_str(), "wb");
  ASSERT_NE(f, nullptr);
  std::fputs("not a vector index", f);
  std::fclose(f);

  PhMemoryVectorIndex index;
  index.add("keep", "still here", {1.0f});
  EXPECT_FALSE(index.load(path)); // bad magic
  EXPECT_EQ(index.size(), 1u);    // contents intact

  EXPECT_FALSE(index.load("/no/such/path/at/all.bin")); // missing file

  std::remove(path.c_str());
}
