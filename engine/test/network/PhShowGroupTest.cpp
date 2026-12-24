// A leader and its followers, on this machine, each with a clock of its own.

#include "network/PhShowGroup.hpp"

#include "core/PhHostClock.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhUdpSocket.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using State = PhShowGroupState;

constexpr int64_t kMs = 1'000'000;
constexpr int64_t kSecond = 1'000'000'000;

int freePort() {
  PhUdpSocket socket;
  socket.bind(PhEndpoint(PhIpAddress::loopback(), 0));
  return socket.localEndpoint().port();
}

bool waitFor(const std::function<bool()> &done,
             std::chrono::seconds most = 8s) {
  const auto end = std::chrono::steady_clock::now() + most;
  while (!done()) {
    if (std::chrono::steady_clock::now() > end)
      return false;
    std::this_thread::sleep_for(5ms);
  }
  return true;
}

// Ahead of this machine's clock, and by `ppm` more all the while.
std::function<int64_t()> clockOf(int64_t aheadNs, double ppm = 0.0) {
  const int64_t start = PhHostClock::now();
  return [=] {
    const int64_t now = PhHostClock::now();
    return now + aheadNs +
           std::llround(static_cast<double>(now - start) * ppm * 1e-6);
  };
}

class PhShowGroupTest : public ::testing::Test {
protected:
  const int port = freePort();

  std::unique_ptr<PhShowGroup> make(PhShowRole role, const std::string &name,
                                    std::function<int64_t()> clock = {},
                                    const std::string &passphrase = "swan") {
    PhShowGroup::Options options;
    options.role = role;
    options.name = name;
    options.passphrase = passphrase;
    options.port = port;
    options.contentOriginNs = clock ? clock() - 100 * kSecond : 0;
    options.clock = std::move(clock);
    return std::make_unique<PhShowGroup>(std::move(options));
  }
  static const PhShowMachine *find(const std::vector<PhShowMachine> &all,
                                   const std::string &name) {
    const auto found = std::ranges::find(all, name, &PhShowMachine::name);
    return found == all.end() ? nullptr : &*found;
  }
};

TEST_F(PhShowGroupTest, AFollowerFindsItsLeaderAndGoesByItsClock) {
  const auto leads = clockOf(5'000 * kSecond, 40.0);
  const auto follows = clockOf(-300 * kSecond);
  auto leader = make(PhShowRole::Leader, "Stage", leads);
  auto follower = make(PhShowRole::Follower, "Left", follows);
  EXPECT_FALSE(follower->isClockKnown() && follower->state() == State::Looking);
  ASSERT_TRUE(waitFor([&] { return follower->state() == State::Following; }))
      << follower->problem();
  EXPECT_TRUE(waitFor([&] { return leader->state() == State::Leading; }));
  std::this_thread::sleep_for(1500ms);
  // Read one after the other: what lies between is theirs, not an error.
  double worst = 0.0;
  for (int i = 0; i < 200; ++i) {
    const int64_t before = leads();
    const int64_t said = follower->leaderTime(follows());
    const int64_t after = leads();
    if (after - before < kMs / 20)
      worst = std::max(worst, std::abs(static_cast<double>(
                                  said - before - (after - before) / 2)));
    std::this_thread::sleep_for(1ms);
  }
  EXPECT_LT(worst * 1e-6, 0.3) << "ms";
  RecordProperty("worstUs", std::to_string(worst * 1e-3));
  const auto here = follower->contentSeconds(follows());
  const auto there = leader->contentSeconds(leads());
  ASSERT_TRUE(here && there);
  EXPECT_NEAR(*here, *there, 0.002);
  EXPECT_NEAR(*there, 101.6, 1.5);
}

TEST_F(PhShowGroupTest, TheLeaderKnowsHowEachIsDoing) {
  auto leader = make(PhShowRole::Leader, "Stage");
  auto left = make(PhShowRole::Follower, "Left");
  auto right = make(PhShowRole::Follower, "右");
  leader->setCondition({"Show", "1.0", 1, 60.0f, 60.0f, false, 0});
  left->setCondition({"Show", "1.0", 2, 59.5f, 60.0f, true, 7});
  right->setCondition({"Other", "1.0", 1, 60.0f, 60.0f, false, 0});
  ASSERT_TRUE(waitFor([&] {
    const auto all = leader->machines();
    const auto *one = find(all, "Left");
    const auto *other = find(all, "右");
    return one && other && one->clockMs >= 0.0 && one->condition.scenes == 2 &&
           !other->condition.project.empty();
  }));
  const auto all = leader->machines();
  ASSERT_EQ(all.size(), 3u);
  EXPECT_TRUE(all[0].isHere);
  EXPECT_EQ(all[0].name, "Stage");
  const auto *one = find(all, "Left");
  EXPECT_EQ(one->condition,
            (PhShowCondition{"Show", "1.0", 2, 59.5f, 60.0f, true, 7}));
  EXPECT_EQ(one->role, PhShowRole::Follower);
  EXPECT_FALSE(one->address.empty());
  EXPECT_EQ(one->remark, "");
  EXPECT_EQ(find(all, "右")->remark, "It has another project open: Other");
  // And each follower knows its leader.
  const auto known = left->machines();
  ASSERT_EQ(known.size(), 2u);
  EXPECT_EQ(known[1].name, "Stage");
  EXPECT_EQ(known[1].role, PhShowRole::Leader);
}

TEST_F(PhShowGroupTest, WhoSaysNothingAnyMoreIsGoneAndTheOthersGoOn) {
  const auto leads = clockOf(900 * kSecond);
  auto leader = make(PhShowRole::Leader, "Stage", leads);
  auto left = make(PhShowRole::Follower, "Left");
  auto right = make(PhShowRole::Follower, "Right");
  ASSERT_TRUE(waitFor([&] {
    return left->state() == State::Following && leader->machines().size() == 3;
  }));
  right.reset();
  ASSERT_TRUE(waitFor([&] {
    const auto all = leader->machines();
    return !find(all, "Right")->isPresent;
  }));
  EXPECT_TRUE(find(leader->machines(), "Left")->isPresent);
  leader.reset();
  ASSERT_TRUE(waitFor([&] { return left->state() == State::Alone; }));
  // It still goes by that clock.
  EXPECT_TRUE(left->isClockKnown());
  EXPECT_LT(std::abs(left->leaderTime(PhHostClock::now()) - leads()), 1 * kMs);
  leader = make(PhShowRole::Leader, "Stage", clockOf(100 * kSecond));
  ASSERT_TRUE(waitFor([&] { return left->state() == State::Following; }));
  EXPECT_LT(std::abs(left->leaderTime(PhHostClock::now()) -
                     (PhHostClock::now() + 100 * kSecond)),
            2 * kMs);
}

TEST_F(PhShowGroupTest, AnotherPassphraseIsAnotherGroup) {
  auto leader = make(PhShowRole::Leader, "Stage");
  auto stranger = make(PhShowRole::Follower, "Left", {}, "goose");
  ASSERT_TRUE(waitFor([&] { return !leader->problem().empty(); }));
  EXPECT_NE(leader->problem().find("another passphrase"), std::string::npos);
  EXPECT_EQ(leader->machines().size(), 1u);
  EXPECT_EQ(stranger->state(), State::Looking);
  EXPECT_FALSE(stranger->contentSeconds(PhHostClock::now()).has_value());
  auto none = make(PhShowRole::Follower, "Left", {}, "");
  EXPECT_EQ(none->state(), State::Failed);
  EXPECT_FALSE(none->problem().empty());
}

TEST_F(PhShowGroupTest, TwoOfOneNameAreToldApart) {
  auto leader = make(PhShowRole::Leader, "Stage");
  auto one = make(PhShowRole::Follower, "Left");
  auto other = make(PhShowRole::Follower, "Left");
  ASSERT_TRUE(waitFor([&] { return leader->machines().size() == 3; }));
  const auto all = leader->machines();
  EXPECT_EQ(all[1].remark, "Another machine has this name");
  EXPECT_EQ(all[2].remark, "Another machine has this name");
}

// The way between the two, which holds packets up.
class Relay {
public:
  Relay(int to, std::function<std::chrono::microseconds(bool back)> delay)
      : _to(PhIpAddress::loopback(), static_cast<uint16_t>(to)),
        _delay(std::move(delay)) {
    _front.bind(PhEndpoint(PhIpAddress::loopback(), 0));
    _behind.bind(PhEndpoint(PhIpAddress::loopback(), 0));
    _front.setBlocking(false);
    _behind.setBlocking(false);
    _thread = std::jthread([this](std::stop_token stop) { run(stop); });
  }
  int port() const { return _front.localEndpoint().port(); }

private:
  struct Held {
    std::chrono::steady_clock::time_point due;
    bool back;
    std::string packet;
  };
  void run(std::stop_token stop) {
    std::vector<char> buffer(2000);
    PhEndpoint from;
    while (!stop.stop_requested()) {
      const auto now = std::chrono::steady_clock::now();
      for (const bool back : {false, true}) {
        PhEndpoint sender;
        while (true) {
          const long size =
              (back ? _behind : _front)
                  .receiveFrom(buffer.data(), buffer.size(), sender);
          if (size <= 0)
            break;
          if (!back)
            from = sender;
          _held.push_back(
              {now + _delay(back), back,
               std::string(buffer.data(), static_cast<size_t>(size))});
        }
      }
      std::erase_if(_held, [&](const Held &held) {
        if (held.due > now)
          return false;
        (held.back ? _front : _behind)
            .sendTo(held.packet.data(), held.packet.size(),
                    held.back ? from : _to);
        return true;
      });
      std::this_thread::sleep_for(20us);
    }
  }
  PhEndpoint _to;
  std::function<std::chrono::microseconds(bool)> _delay;
  PhUdpSocket _front, _behind;
  std::deque<Held> _held;
  std::jthread _thread;
};

TEST_F(PhShowGroupTest, ANetworkThatHoldsPacketsUpDoesNotShakeTheClock) {
  const auto leads = clockOf(77 * kSecond, -30.0);
  auto leader = make(PhShowRole::Leader, "Stage", leads);
  int count = 0;
  // One in three is held up by 8 ms, on its way there or on its way back.
  Relay relay(port, [&](bool back) {
    ++count;
    return std::chrono::microseconds(300 + (count % 3 == 0 ? 8000 : 0) +
                                     (back ? 40 : 0));
  });
  PhShowGroup::Options options;
  options.role = PhShowRole::Follower;
  options.name = "Left";
  options.passphrase = "swan";
  options.leader = "127.0.0.1";
  options.port = relay.port();
  PhShowGroup follower(options);
  ASSERT_TRUE(waitFor([&] { return follower.state() == State::Following; }))
      << follower.problem();
  std::this_thread::sleep_for(2s);
  double worst = 0.0;
  for (int i = 0; i < 1000; ++i) {
    const int64_t error = follower.leaderTime(PhHostClock::now()) - leads();
    worst = std::max(worst, std::abs(static_cast<double>(error)) * 1e-6);
    std::this_thread::sleep_for(1ms);
  }
  EXPECT_LT(worst, 0.6) << "ms";
  RecordProperty("worstUs", std::to_string(worst * 1e3));
}

} // namespace
