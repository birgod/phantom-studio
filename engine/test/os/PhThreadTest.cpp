#include <PhThread.hpp>
#include <atomic>
#include <gtest/gtest.h>
#include <thread>

TEST(PhThreadTest, HardwareConcurrencyIsPositive) {
  EXPECT_GT(PhThread::hardwareConcurrency(), 0u);
}

TEST(PhThreadTest, SetCurrentThreadNameDoesNotCrash) {
  std::atomic<bool> ran{false};
  std::jthread thread([&] {
    PhThread::setCurrentThreadName("test-thread");
    ran = true;
  });
  thread.join();
  EXPECT_TRUE(ran);
}

TEST(PhThreadTest, SetCurrentThreadPriorityDoesNotCrash) {
  std::atomic<bool> ran{false};
  std::jthread thread([&] {
    PhThread::setCurrentThreadPriority(PhThread::Priority::High);
    ran = true;
  });
  thread.join();
  EXPECT_TRUE(ran);
}
