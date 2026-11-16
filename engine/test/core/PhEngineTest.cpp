#include <PhEngine.hpp>

#include <atomic>
#include <stdexcept>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

class PhEngineTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::getInstance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }
};

// What a worker posts runs on the thread that updates, at the next update,
// in the order it was posted -- and not before.
TEST_F(PhEngineTest, PostedTasksRunAtTheNextUpdate) {
  auto &engine = PhEngine::getInstance();
  const std::thread::id updater = std::this_thread::get_id();
  std::vector<int> ran;
  std::thread::id ranOn;

  std::thread worker([&] {
    engine.post([&] {
      ranOn = std::this_thread::get_id();
      ran.push_back(1);
    });
    engine.post([&] { ran.push_back(2); });
  });
  worker.join();
  EXPECT_TRUE(ran.empty());

  engine.update();
  EXPECT_EQ(ran, (std::vector<int>{1, 2}));
  EXPECT_EQ(ranOn, updater);

  engine.update();
  EXPECT_EQ(ran.size(), 2u); // once only
}

// A task that throws is logged and does not keep the rest from running.
TEST_F(PhEngineTest, ThrowingTaskDoesNotStopTheOthers) {
  auto &engine = PhEngine::getInstance();
  bool after = false;
  engine.post([] { throw std::runtime_error("posted failure"); });
  engine.post([&] { after = true; });
  engine.update();
  EXPECT_TRUE(after);
}

// A task posted from a task waits for the update after.
TEST_F(PhEngineTest, TaskPostedDuringUpdateWaitsForTheNext) {
  auto &engine = PhEngine::getInstance();
  int count = 0;
  engine.post([&] {
    ++count;
    engine.post([&] { ++count; });
  });
  engine.update();
  EXPECT_EQ(count, 1);
  engine.update();
  EXPECT_EQ(count, 2);
}
