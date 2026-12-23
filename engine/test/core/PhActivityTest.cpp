#include <core/PhActivity.hpp>

#include <algorithm>
#include <atomic>
#include <optional>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

TEST(PhActivityTest, ItIsThereForAsLongAsItGoesOn) {
  EXPECT_TRUE(PhActivity::current().empty());
  std::optional<PhActivity> first;
  first.emplace("Opening Stage");
  {
    PhActivity second("Compiling Wave");
    second.setPart(0.25);
    const auto all = PhActivity::current();
    ASSERT_EQ(all.size(), 2u);
    // The one that began first in front.
    EXPECT_EQ(all[0].title, "Opening Stage");
    EXPECT_LT(all[0].part, 0.0) << "nobody said how far it is";
    EXPECT_EQ(all[1].title, "Compiling Wave");
    EXPECT_EQ(all[1].part, 0.25);
    EXPECT_GE(all[1].beganNs, all[0].beganNs);
    second.setPart(3.0);
    EXPECT_EQ(PhActivity::current()[1].part, 1.0);
  }
  ASSERT_EQ(PhActivity::current().size(), 1u);
  first.reset();
  EXPECT_TRUE(PhActivity::current().empty());
}

TEST(PhActivityTest, ThreadsBeginAndEndThemWhileTheyAreRead) {
  std::atomic<bool> stop{false};
  std::vector<std::jthread> threads;
  for (int i = 0; i < 4; ++i)
    threads.emplace_back([&stop] {
      while (!stop) {
        PhActivity activity("Work");
        activity.setPart(0.5);
      }
    });
  size_t most = 0;
  for (int i = 0; i < 2000; ++i)
    most = std::max(most, PhActivity::current().size());
  stop = true;
  threads.clear();
  EXPECT_LE(most, 4u);
  EXPECT_TRUE(PhActivity::current().empty());
}
