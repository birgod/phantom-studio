#include <PhThread.hpp>
#include <atomic>
#include <chrono>
#include <gtest/gtest.h>
#include <mutex>

TEST(PhThreadTest, RunsFunction) {
  std::atomic<bool> ran{false};
  PhThread thread;
  thread.start([&] { ran = true; });
  thread.join();
  EXPECT_TRUE(ran);
}

TEST(PhThreadTest, JoinableBeforeAndAfterJoin) {
  PhThread thread;
  EXPECT_FALSE(thread.joinable());
  thread.start([] {});
  EXPECT_TRUE(thread.joinable());
  thread.join();
  EXPECT_FALSE(thread.joinable());
}

TEST(PhThreadTest, RestartAfterJoin) {
  std::atomic<int> count{0};
  PhThread thread;
  thread.start([&] { ++count; });
  thread.join();
  thread.start([&] { ++count; });
  thread.join();
  EXPECT_EQ(count, 2);
}

TEST(PhThreadTest, MoveTransfersOwnership) {
  std::atomic<bool> ran{false};
  PhThread a;
  a.start([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    ran = true;
  });
  PhThread b = std::move(a);
  EXPECT_FALSE(a.joinable());
  EXPECT_TRUE(b.joinable());
  b.join();
  EXPECT_TRUE(ran);
}

TEST(PhThreadTest, HardwareConcurrencyIsPositive) {
  EXPECT_GT(PhThread::hardwareConcurrency(), 0u);
}

TEST(PhThreadTest, SetNameDoesNotCrash) {
  PhThread thread;
  thread.start([] {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  });
  thread.setName("test-thread");
  thread.join();
}

TEST(PhThreadTest, SetPriorityDoesNotCrash) {
  PhThread thread;
  thread.start([] {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  });
  thread.setPriority(PhThread::Priority::High);
  thread.join();
}
