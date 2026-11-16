#include <os/PhThread.hpp>

#include <atomic>
#include <thread>

#include <gtest/gtest.h>

#if defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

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

// "Does not crash" is what the test above checks, and it is why a version of
// this function that did nothing at all went unnoticed: it used SCHED_OTHER's
// sched_priority, which must be 0, so every call returned EINVAL and changed
// nothing. A priority test has to read the priority back.
TEST(PhThreadTest, LoweringPriorityTakesEffect) {
#if defined(__linux__)
  std::atomic<bool> ran{false};
  std::jthread thread([&] {
    const pid_t tid = static_cast<pid_t>(syscall(SYS_gettid));
    errno = 0;
    const int before = getpriority(PRIO_PROCESS, tid);
    ASSERT_EQ(errno, 0);

    PhThread::setCurrentThreadPriority(PhThread::Priority::Low);

    errno = 0;
    const int after = getpriority(PRIO_PROCESS, tid);
    ASSERT_EQ(errno, 0);
    EXPECT_GT(after, before) << "Low left the thread where it was";
    ran = true;
  });
  thread.join();
  EXPECT_TRUE(ran);
#else
  // Windows and macOS have their own knobs, with no portable way to read the
  // effect back; there the call is covered by the crash test above.
  GTEST_SKIP() << "priority is only readable back on Linux";
#endif
}

// Raising is a request that a stock desktop Linux refuses (RLIMIT_NICE is 0),
// so this pins the honest half of the contract: asking must be harmless, and
// the thread keeps running at whatever it was given.
TEST(PhThreadTest, RaisingPriorityIsHarmlessWhenRefused) {
  std::atomic<bool> ran{false};
  std::jthread thread([&] {
    PhThread::setCurrentThreadPriority(PhThread::Priority::High);
    PhThread::setCurrentThreadPriority(PhThread::Priority::Normal);
    ran = true;
  });
  thread.join();
  EXPECT_TRUE(ran);
}
