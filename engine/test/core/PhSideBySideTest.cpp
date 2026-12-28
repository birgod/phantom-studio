#include "core/PhSideBySide.hpp"

#include <atomic>
#include <memory>
#include <stdexcept>
#include <vector>

#include <gtest/gtest.h>

TEST(PhSideBySideTest, EachIsCalledOnce) {
  phSideBySide(0, [](size_t) { FAIL(); });
  std::vector<std::atomic<int>> calls(1000);
  phSideBySide(calls.size(), [&](size_t i) { ++calls[i]; });
  for (const auto &count : calls)
    EXPECT_EQ(count, 1);
}

// Several models at once, each with its pictures.
TEST(PhSideBySideTest, OneInAnotherIsDoneToo) {
  std::atomic<int> calls{0};
  phSideBySide(40, [&](size_t) { phSideBySide(40, [&](size_t) { ++calls; }); });
  EXPECT_EQ(calls, 1600);
}

TEST(PhSideBySideTest, WhatOneThrowsArrivesAndTheOthersAreDone) {
  std::atomic<int> calls{0};
  EXPECT_THROW(phSideBySide(50,
                            [&](size_t i) {
                              ++calls;
                              if (i % 10 == 3)
                                throw std::runtime_error("no");
                            }),
               std::runtime_error);
  EXPECT_EQ(calls, 50);
}
