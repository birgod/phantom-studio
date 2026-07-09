#include "PhVectorStore.hpp"
#include <gtest/gtest.h>

TEST(PhVectorStoreTest, SearchReturnsNearestByCosine) {
  PhVectorStore store;
  store.add("x", "along x", {1.0f, 0.0f});
  store.add("y", "along y", {0.0f, 1.0f});
  store.add("xy", "diagonal", {1.0f, 1.0f});

  // Query close to x.
  auto hits = store.search({0.9f, 0.1f}, 2);
  ASSERT_EQ(hits.size(), 2u);
  EXPECT_EQ(hits[0].id, "x"); // nearest
  EXPECT_EQ(hits[0].text, "along x");
  EXPECT_GT(hits[0].score, hits[1].score);
  EXPECT_NEAR(hits[0].score, 1.0f, 0.02f);
}

TEST(PhVectorStoreTest, SkipsDimensionMismatchAndEmpty) {
  PhVectorStore store;
  store.add("a", "two dims", {1.0f, 0.0f});
  store.add("b", "three dims", {1.0f, 0.0f, 0.0f});

  auto hits = store.search({1.0f, 0.0f}, 5);
  ASSERT_EQ(hits.size(), 1u); // the 3-dim record is skipped
  EXPECT_EQ(hits[0].id, "a");

  EXPECT_TRUE(store.search({}, 3).empty());
  EXPECT_TRUE(store.search({1.0f, 0.0f}, 0).empty());
}
