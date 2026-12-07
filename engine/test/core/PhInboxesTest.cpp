#include "core/PhInboxes.hpp"

#include "core/PhRecentLog.hpp"

#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using Inboxes = PhInboxes<int, std::string>;

// Even numbers to "even", odd to "odd", all to "".
bool wants(const std::string &filter, int item) {
  return filter.empty() || filter == (item % 2 == 0 ? "even" : "odd");
}

} // namespace

TEST(PhInboxes, EachListenerTakesWhatItsFilterWants) {
  Inboxes inboxes;
  auto even = inboxes.open("even");
  auto all = inboxes.open("");
  for (int i = 1; i <= 4; ++i)
    inboxes.deliver(i, 100, wants);
  EXPECT_EQ(even->take(), (std::vector<int>{2, 4}));
  EXPECT_EQ(all->take(), (std::vector<int>{1, 2, 3, 4}));
  // Taken once.
  EXPECT_TRUE(even->take().empty());
}

TEST(PhInboxes, DeliverSaysHowManyTookIt) {
  Inboxes inboxes;
  EXPECT_EQ(inboxes.deliver(1, 100, wants), 0u);
  auto odd = inboxes.open("odd");
  auto all = inboxes.open("");
  EXPECT_EQ(inboxes.deliver(1, 100, wants), 2u);
  EXPECT_EQ(inboxes.deliver(2, 100, wants), 1u);
}

TEST(PhInboxes, AFullInboxDropsItsOldestAndHandsThemBack) {
  Inboxes inboxes;
  auto all = inboxes.open("");
  std::vector<int> dropped;
  for (int i = 1; i <= 5; ++i)
    inboxes.deliver(i, 3, wants, &dropped);
  EXPECT_EQ(all->take(), (std::vector<int>{3, 4, 5}));
  EXPECT_EQ(dropped, (std::vector<int>{1, 2}));
  EXPECT_EQ(inboxes.dropped(), 2u);
}

TEST(PhInboxes, AClosedInboxTakesNothingMore) {
  Inboxes inboxes;
  auto all = inboxes.open("");
  inboxes.deliver(1, 100, wants);
  inboxes.close(all);
  EXPECT_TRUE(inboxes.empty());
  EXPECT_EQ(inboxes.deliver(2, 100, wants), 0u);
  // What came before it closed is still there for whoever holds it.
  EXPECT_EQ(all->take(), (std::vector<int>{1}));
}

TEST(PhInboxes, FiltersAreThoseOfTheOpenInboxes) {
  Inboxes inboxes;
  auto a = inboxes.open("even");
  auto b = inboxes.open("odd");
  EXPECT_EQ(inboxes.filters(), (std::vector<std::string>{"even", "odd"}));
  inboxes.close(a);
  EXPECT_EQ(inboxes.filters(), (std::vector<std::string>{"odd"}));
}

TEST(PhRecentLog, KeepsTheLastFewOldestFirst) {
  PhRecentLog log(2);
  EXPECT_EQ(log.toJson(), "[]");
  log.add(R"({"n":1})");
  log.add(R"({"n":2})");
  log.add(R"({"n":3})");
  EXPECT_EQ(log.toJson(), R"([{"n":2},{"n":3}])");
  log.clear();
  EXPECT_EQ(log.toJson(), "[]");
}

TEST(PhRecentLog, ARefusalSaysWhy) {
  PhRecentLog log;
  log.addRefused(R"({"from":"a"})", R"(bad "sig")");
  EXPECT_EQ(log.toJson(), R"([{"from":"a","refused":"bad \"sig\""}])");
  // Not an object: the reason alone.
  log.clear();
  log.addRefused("not json", "why");
  EXPECT_EQ(log.toJson(), R"([{"refused":"why"}])");
}
