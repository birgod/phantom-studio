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

// How far off, in ms, `follower` is from the leader's clock at the most, of
// `count` times it is asked. The two are read one after the other: what lies
// between is theirs, not an error.
double worstOf(const PhShowGroup &follower,
               const std::function<int64_t()> &follows,
               const std::function<int64_t()> &leads, int count) {
  double worst = 0.0;
  for (int i = 0; i < count;) {
    const int64_t before = leads();
    const int64_t said = follower.leaderTime(follows());
    const int64_t after = leads();
    if (after - before < kMs / 20) {
      worst = std::max(worst, std::abs(static_cast<double>(
                                  said - before - (after - before) / 2)));
      ++i;
    }
    std::this_thread::sleep_for(1ms);
  }
  return worst * 1e-6;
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
  const int64_t begun = leads();
  auto leader = make(PhShowRole::Leader, "Stage", leads);
  auto follower = make(PhShowRole::Follower, "Left", follows);
  EXPECT_FALSE(follower->isClockKnown() && follower->state() == State::Looking);
  ASSERT_TRUE(waitFor([&] { return follower->state() == State::Following; }))
      << follower->problem();
  EXPECT_TRUE(waitFor([&] { return leader->state() == State::Leading; }));
  std::this_thread::sleep_for(1500ms);
  const double worst = worstOf(*follower, follows, leads, 200);
  EXPECT_LT(worst, 0.3) << "ms";
  RecordProperty("worstUs", std::to_string(worst * 1e3));
  const auto here = follower->contentSeconds(follows());
  const auto there = leader->contentSeconds(leads());
  ASSERT_TRUE(here && there);
  EXPECT_NEAR(*here, *there, 0.002);
  // However long all that took.
  EXPECT_NEAR(*there, 100.0 + static_cast<double>(leads() - begun) * 1e-9, 0.5);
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

// The way between the two, which holds packets up: as long as it is told to and
// no longer, or the clocks are off by what this added. So it does not go by a
// short sleep, which is one of milliseconds on Windows.
class Relay {
public:
  Relay(int to, std::function<std::chrono::microseconds(bool back)> delay)
      : _to(PhIpAddress::loopback(), static_cast<uint16_t>(to)),
        _delay(std::move(delay)) {
    _socket.bind(PhEndpoint(PhIpAddress::loopback(), 0));
    _socket.setBlocking(false);
    _thread = std::jthread([this](std::stop_token stop) { run(stop); });
  }
  int port() const { return _socket.localEndpoint().port(); }

private:
  using Clock = std::chrono::steady_clock;
  struct Held {
    Clock::time_point due;
    bool back;
    std::string packet;
  };
  void run(std::stop_token stop) {
    std::vector<char> buffer(2000);
    PhEndpoint follower;
    while (!stop.stop_requested()) {
      PhEndpoint sender;
      while (true) {
        const long size =
            _socket.receiveFrom(buffer.data(), buffer.size(), sender);
        if (size <= 0)
          break;
        const bool back = sender.port() == _to.port();
        if (!back)
          follower = sender;
        _held.push_back(
            {Clock::now() + _delay(back), back,
             std::string(buffer.data(), static_cast<size_t>(size))});
      }
      auto next = Clock::now() + 20ms;
      std::erase_if(_held, [&](const Held &held) {
        if (held.due > Clock::now()) {
          next = std::min(next, held.due);
          return false;
        }
        _socket.sendTo(held.packet.data(), held.packet.size(),
                       held.back ? follower : _to);
        return true;
      });
      if (next - Clock::now() > 4ms)
        _socket.waitReadable(1ms);
      else
        std::this_thread::yield();
    }
  }
  PhEndpoint _to;
  std::function<std::chrono::microseconds(bool)> _delay;
  PhUdpSocket _socket;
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
  const double worst = worstOf(follower, PhHostClock::now, leads, 1000);
  EXPECT_LT(worst, 0.6) << "ms";
  RecordProperty("worstUs", std::to_string(worst * 1e3));
}

PhShowScene sceneOf(const std::string &path, int64_t atNs, size_t players) {
  PhShowScene scene;
  scene.path = path;
  scene.key = phShowKey(path);
  scene.state = PhShowScene::State::Running;
  scene.run = 7;
  scene.atNs = atNs;
  scene.age = 12.5;
  for (size_t i = 0; i < players; ++i)
    scene.heads.push_back({phShowKey(std::to_string(i)),
                           PhPlaybackState::Playing, false, true, 1.0f, atNs,
                           static_cast<double>(i)});
  return scene;
}

TEST_F(PhShowGroupTest, WhatTheLeaderPlaysIsKnownToAll) {
  const auto leads = clockOf(5'000 * kSecond);
  auto leader = make(PhShowRole::Leader, "Stage", leads);
  auto left = make(PhShowRole::Follower, "Left", clockOf(-9 * kSecond));
  ASSERT_TRUE(waitFor([&] { return left->state() == State::Following; }));
  EXPECT_TRUE(left->scenes().empty());

  // More than go into one packet.
  PhShowScene scene = sceneOf("assets://舞台.asset", leads(), 100);
  leader->publish(scene);
  ASSERT_TRUE(waitFor([&] {
    const auto heard = left->scene(scene.key);
    return heard && heard->heads.size() == 100;
  }));
  auto heard = *left->scene(scene.key);
  EXPECT_EQ(heard.path, scene.path);
  EXPECT_EQ(heard.state, PhShowScene::State::Running);
  EXPECT_EQ(heard.run, 7u);
  EXPECT_DOUBLE_EQ(heard.age, 12.5);
  for (const PhShowPlayhead &head : scene.heads) {
    const auto found =
        std::ranges::find(heard.heads, head.key, &PhShowPlayhead::key);
    ASSERT_NE(found, heard.heads.end());
    EXPECT_EQ(found->state, PhPlaybackState::Playing);
    EXPECT_TRUE(found->loop);
    EXPECT_FALSE(found->isConducted);
    EXPECT_DOUBLE_EQ(found->positionAt(head.atNs + kSecond),
                     head.position + 1.0);
  }

  // One that comes later hears of it as well.
  auto right = make(PhShowRole::Follower, "Right");
  EXPECT_TRUE(waitFor([&] {
    const auto known = right->scene(scene.key);
    return known && known->heads.size() == 100;
  }));

  // A change is there at once, not with the next repeat.
  double worst = 0.0;
  for (int i = 1; i <= 8; ++i) {
    std::this_thread::sleep_for(100ms);
    scene.heads[0].position = 1000.0 * i;
    scene.heads[0].atNs = leads();
    const auto start = std::chrono::steady_clock::now();
    leader->publish(scene);
    ASSERT_TRUE(waitFor([&] {
      const auto known = left->scene(scene.key);
      for (const PhShowPlayhead &head : known->heads)
        if (head.key == scene.heads[0].key)
          return head.position == 1000.0 * i;
      return false;
    }));
    worst = std::max(worst, std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() - start)
                                .count());
  }
  EXPECT_LT(worst, 50.0) << "ms";
  RecordProperty("worstMs", std::to_string(worst));

  scene.state = PhShowScene::State::Closed;
  scene.heads.clear();
  leader->publish(scene);
  EXPECT_TRUE(waitFor([&] {
    const auto known = left->scene(scene.key);
    return known && known->state == PhShowScene::State::Closed;
  }));
  EXPECT_TRUE(waitFor([&] { return left->scenes().empty(); }));
}

TEST_F(PhShowGroupTest, PartsOfOnePlaySnapshotOutOfOrderAreAllKept) {
  const auto leads = clockOf(5'000 * kSecond);
  auto leader = make(PhShowRole::Leader, "Stage", leads);

  // Delivers the first Play snapshot in reverse packet order once a repeat
  // arrives, and drops every repeat so reordering alone must succeed.
  PhUdpSocket socket;
  ASSERT_TRUE(socket.bind(PhEndpoint(PhIpAddress::loopback(), 0)));
  socket.setBlocking(false);
  const int relayPort = socket.localEndpoint().port();
  const PhEndpoint to(PhIpAddress::loopback(), static_cast<uint16_t>(port));
  std::atomic<size_t> sentParts{0};
  std::jthread relay([&](std::stop_token stop) {
    std::vector<char> buffer(2000);
    PhEndpoint follower;
    bool hasFirst = false;
    bool sent = false;
    uint32_t firstNumber = 0;
    std::vector<std::string> firstBatch;
    while (!stop.stop_requested()) {
      if (!socket.waitReadable(5ms))
        continue;
      PhEndpoint sender;
      while (true) {
        const long size =
            socket.receiveFrom(buffer.data(), buffer.size(), sender);
        if (size <= 0)
          break;
        const bool back = sender.port() == to.port();
        if (!back) {
          follower = sender;
          socket.sendTo(buffer.data(), static_cast<size_t>(size), to);
          continue;
        }
        const auto *bytes = reinterpret_cast<const uint8_t *>(buffer.data());
        const bool isPlay = size >= 18 && bytes[5] == 4;
        if (!isPlay) {
          socket.sendTo(buffer.data(), static_cast<size_t>(size), follower);
          continue;
        }
        const uint32_t number = static_cast<uint32_t>(bytes[14]) |
                                (static_cast<uint32_t>(bytes[15]) << 8) |
                                (static_cast<uint32_t>(bytes[16]) << 16) |
                                (static_cast<uint32_t>(bytes[17]) << 24);
        if (!hasFirst) {
          hasFirst = true;
          firstNumber = number;
        }
        if (number == firstNumber && !sent) {
          firstBatch.emplace_back(buffer.data(), static_cast<size_t>(size));
        } else if (!sent) {
          sent = true;
          sentParts = firstBatch.size();
          for (auto it = firstBatch.rbegin(); it != firstBatch.rend(); ++it)
            socket.sendTo(it->data(), it->size(), follower);
        }
      }
    }
  });

  PhShowGroup::Options options;
  options.role = PhShowRole::Follower;
  options.name = "Left";
  options.passphrase = "swan";
  options.leader = "127.0.0.1";
  options.port = relayPort;
  PhShowGroup follower(options);
  ASSERT_TRUE(waitFor([&] { return follower.state() == State::Following; }))
      << follower.problem();

  const PhShowScene scene = sceneOf("assets://舞台.asset", leads(), 100);
  leader->publish(scene);
  ASSERT_TRUE(waitFor([&] {
    const auto heard = follower.scene(scene.key);
    return heard && heard->heads.size() == 100;
  }));
  EXPECT_GT(sentParts.load(), 1u);
  const auto heard = *follower.scene(scene.key);
  for (const PhShowPlayhead &head : scene.heads) {
    const auto found =
        std::ranges::find(heard.heads, head.key, &PhShowPlayhead::key);
    EXPECT_NE(found, heard.heads.end());
  }
}

TEST_F(PhShowGroupTest, WithoutItsLeaderNothingIsSaidToPlay) {
  auto leader = make(PhShowRole::Leader, "Stage");
  auto left = make(PhShowRole::Follower, "Left");
  ASSERT_TRUE(waitFor([&] { return left->state() == State::Following; }));
  leader->publish(sceneOf("assets://Show.asset", PhHostClock::now(), 3));
  ASSERT_TRUE(waitFor([&] { return left->scenes().size() == 1; }));
  leader.reset();
  EXPECT_TRUE(waitFor([&] { return left->scenes().empty(); }));
}

TEST_F(PhShowGroupTest, WhatIsSharedIsTheSameEverywhere) {
  auto leader = make(PhShowRole::Leader, "Stage");
  auto left = make(PhShowRole::Follower, "Left");
  const auto of = [](const PhShowGroup &group, uint64_t key) {
    for (const PhShowValues &one : group.shared())
      if (one.key == key)
        return *one.bytes;
    return std::string();
  };
  // Longer than a packet, and as long as it may be.
  std::string longest(PhShowGroup::kLongestValues, ' ');
  for (size_t i = 0; i < longest.size(); ++i)
    longest[i] = static_cast<char>(i * 7 + i / 256);
  EXPECT_TRUE(leader->share(1, "one"));
  EXPECT_TRUE(leader->share(2, longest));
  EXPECT_FALSE(leader->share(3, longest + "!"));
  EXPECT_FALSE(left->share(4, "from a follower"));
  ASSERT_TRUE(waitFor([&] { return left->shared().size() == 2; }));
  EXPECT_EQ(of(*left, 1), "one");
  EXPECT_EQ(of(*left, 2), longest);

  // Said again, it is no change.
  const uint64_t changes = left->sharedChanges();
  leader->share(1, "one");
  std::this_thread::sleep_for(400ms);
  EXPECT_EQ(left->sharedChanges(), changes);

  // The last of many counts, for one that comes later too.
  for (int i = 0; i <= 200; ++i) {
    leader->share(1, std::to_string(i));
    std::this_thread::sleep_for(1ms);
  }
  EXPECT_TRUE(waitFor([&] { return of(*left, 1) == "200"; }));
  auto right = make(PhShowRole::Follower, "Right");
  EXPECT_TRUE(waitFor(
      [&] { return of(*right, 1) == "200" && of(*right, 2) == longest; }));

  leader->share(2, {});
  EXPECT_TRUE(waitFor([&] { return left->shared().size() == 1; }));
  leader.reset();
  EXPECT_TRUE(waitFor([&] { return left->shared().empty(); }));
}

} // namespace
