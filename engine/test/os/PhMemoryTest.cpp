#include <os/PhMemory.hpp>

#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

TEST(PhMemoryTest, WhatTheProgramTakesGrowsWithIt) {
  const uint64_t before = PhMemory::usedByProcess();
  ASSERT_GT(before, uint64_t{1} << 20);
  constexpr size_t kBytes = size_t{128} << 20;
  std::vector<uint8_t> held(kBytes);
  // Every page written to, or the system would not have given it yet; and
  // volatile, or the compiler leaves the whole vector out.
  volatile uint8_t *bytes = held.data();
  for (size_t i = 0; i < kBytes; i += 1024)
    bytes[i] = 1;
  EXPECT_GT(PhMemory::usedByProcess(), before + kBytes * 9 / 10);
}
