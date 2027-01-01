#include <core/PhReadAhead.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

bool soon(const std::function<bool()> &is) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!is()) {
    if (std::chrono::steady_clock::now() > end)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return true;
}

// Numbers, each of a hundred bytes, and which were read.
struct Numbers {
  std::mutex mutex;
  std::vector<size_t> read;

  PhReadAhead::Reader reader() {
    return [this](size_t index) {
      const std::lock_guard lock(mutex);
      read.push_back(index);
      return PhReadAhead::Read{std::make_shared<const size_t>(index), 100, {}};
    };
  }
  size_t count() {
    const std::lock_guard lock(mutex);
    return read.size();
  }
  std::set<size_t> all() {
    const std::lock_guard lock(mutex);
    return {read.begin(), read.end()};
  }
};

size_t numberOf(const PhReadAhead::Item &item) {
  return item ? *std::static_pointer_cast<const size_t>(item) : SIZE_MAX;
}

} // namespace

TEST(PhReadAhead, ReadsWhatComesNext) {
  Numbers numbers;
  PhReadAhead ahead(std::make_shared<PhReadAhead::Pool>(100000, 2));
  ahead.setSource(10, numbers.reader());
  EXPECT_EQ(ahead.get(4), nullptr) << "nothing waits for it";
  ASSERT_TRUE(soon([&] { return ahead.find(4) != nullptr; }));
  EXPECT_EQ(numberOf(ahead.get(4)), 4u);
  ASSERT_TRUE(soon([&] { return ahead.find(9) != nullptr; }));
  EXPECT_FALSE(numbers.all().contains(3)) << "not before, unless it goes round";
  EXPECT_EQ(numbers.count(), 6u) << "each once";

  ahead.get(9, false, true);
  ASSERT_TRUE(soon([&] { return ahead.find(3) != nullptr; }));
  EXPECT_EQ(numbers.count(), 10u);
}

TEST(PhReadAhead, GoesBackwards) {
  Numbers numbers;
  PhReadAhead ahead(std::make_shared<PhReadAhead::Pool>(100000, 1));
  ahead.setSource(10, numbers.reader());
  // Asked for at each picture, as all of it is.
  ASSERT_TRUE(soon([&] {
    ahead.get(3, true);
    return ahead.find(0) != nullptr;
  }));
  EXPECT_EQ(numbers.all(), (std::set<size_t>{0, 1, 2, 3}));
}

// What is shown and what comes next stay, whatever room there is.
TEST(PhReadAhead, KeepsWithinItsRoom) {
  Numbers numbers;
  const auto pool = std::make_shared<PhReadAhead::Pool>(500, 2);
  PhReadAhead ahead(pool);
  ahead.setSource(100, numbers.reader());
  for (size_t i = 0; i < 100; ++i) {
    ahead.get(i);
    ASSERT_TRUE(soon([&] { return ahead.find(i) != nullptr; })) << i;
    EXPECT_LE(pool->heldBytes(), 500u);
  }
  EXPECT_EQ(ahead.find(0), nullptr);
}

TEST(PhReadAhead, SaysWhatCouldNotBeRead) {
  PhReadAhead ahead(std::make_shared<PhReadAhead::Pool>(1000, 1));
  ahead.setSource(3, [](size_t index) -> PhReadAhead::Read {
    if (index == 1)
      throw std::runtime_error("torn");
    return {std::make_shared<const size_t>(index), 1, {}};
  });
  ASSERT_TRUE(soon([&] {
    ahead.get(0);
    return ahead.find(2) != nullptr;
  }));
  EXPECT_TRUE(ahead.isBroken(1));
  EXPECT_FALSE(ahead.isBroken(0));
  EXPECT_EQ(ahead.brokenIndex(), 1u);
  EXPECT_EQ(ahead.error(), "torn");
}

// Each mesh of a file has its own, and all of them one room and its threads.
TEST(PhReadAhead, SeveralShareOnePool) {
  Numbers first, second;
  const auto pool = std::make_shared<PhReadAhead::Pool>(1000, 2);
  PhReadAhead a(pool);
  auto b = std::make_unique<PhReadAhead>(pool);
  a.setSource(50, first.reader());
  b->setSource(50, second.reader());
  for (size_t i = 0; i < 50; ++i) {
    a.get(i);
    b->get(i);
    ASSERT_TRUE(soon([&] { return a.find(i) && b->find(i); })) << i;
    EXPECT_LE(pool->heldBytes(), 1000u);
  }
  EXPECT_EQ(pool->heldBytes(), a.heldBytes() + b->heldBytes());
  b.reset();
  EXPECT_EQ(pool->heldBytes(), a.heldBytes());
}

// Another source, or none, does not get what the last one was still reading.
TEST(PhReadAhead, LetsGoOfWhatItWasReading) {
  std::atomic<bool> go = false, isReading = false;
  auto ahead = std::make_unique<PhReadAhead>(
      std::make_shared<PhReadAhead::Pool>(1000, 1));
  ahead->setSource(1, [&](size_t) {
    isReading = true;
    while (!go)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return PhReadAhead::Read{std::make_shared<const size_t>(7), 1, {}};
  });
  ahead->get(0);
  ASSERT_TRUE(soon([&] { return isReading.load(); }));
  Numbers numbers;
  ahead->setSource(1, numbers.reader());
  go = true;
  ahead->get(0);
  ASSERT_TRUE(soon([&] { return ahead->find(0) != nullptr; }));
  EXPECT_EQ(numberOf(ahead->find(0)), 0u);
  ahead->release();
  EXPECT_EQ(ahead->find(0), nullptr);
  EXPECT_EQ(ahead->heldBytes(), 0u);
}
