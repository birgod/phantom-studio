// This machine in a group as its settings say, and what its scenes count by.

#include "network/PhShowGroupServer.hpp"

#include "PhEngine.hpp"
#include "core/PhHostClock.hpp"
#include "core/PhShowClock.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhShowGroupSettings.hpp"
#include "network/PhUdpSocket.hpp"
#include "settings/PhSettingsServer.hpp"

#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

constexpr int64_t kSecond = 1'000'000'000;

class PhShowGroupServerTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.display = PhEngineDisplay::Off;
    config.gpu = PhEngineGpu::Off;
    config.secrets[PhShowGroupSettings::kSecret] = "swan";
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    show = PhEngine::instance().findSubsystem<PhShowGroupServer>();
    settings = PhSettingsServer::section<PhShowGroupSettings>();
    ASSERT_NE(show, nullptr);
    ASSERT_NE(settings, nullptr);
    before = *settings;
    PhUdpSocket socket;
    socket.bind(PhEndpoint(PhIpAddress::loopback(), 0));
    settings->port = socket.localEndpoint().port();
    settings->machine = "Left";
  }
  void TearDown() override {
    *settings = before;
    waitFor([&] { return show->state() == PhShowGroupState::Off; });
  }
  bool waitFor(const std::function<bool()> &done) const {
    const auto end = std::chrono::steady_clock::now() + 8s;
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      show->update();
      std::this_thread::sleep_for(5ms);
    }
    return true;
  }

  PhShowGroupServer *show = nullptr;
  PhShowGroupSettings *settings = nullptr;
  PhShowGroupSettings before;
};

TEST_F(PhShowGroupServerTest, ContentsCountByTheLeaderWhileItIsFollowed) {
  const auto own = [] {
    const int64_t now = PhHostClock::now();
    return PhShowClock::contentSeconds(now) -
           static_cast<double>(now - PhShowClock::contentOrigin()) * 1e-9;
  };
  EXPECT_NEAR(own(), 0.0, 1e-6);
  EXPECT_EQ(show->status(), "This machine plays by itself");

  // Its contents have run for 500 s already, by a clock of its own.
  const auto clock = [] { return PhHostClock::now() - 80 * kSecond; };
  PhShowGroup::Options options;
  options.role = PhShowRole::Leader;
  options.name = "Stage";
  options.passphrase = "swan";
  options.port = settings->port;
  options.clock = clock;
  options.contentOriginNs = clock() - 500 * kSecond;
  const PhShowGroup leader(options);
  settings->role = PhShowRole::Follower;
  ASSERT_TRUE(
      waitFor([&] { return show->state() == PhShowGroupState::Following; }));
  EXPECT_EQ(show->status(), "Following 'Stage'");
  EXPECT_NEAR(PhShowClock::contentSeconds(PhHostClock::now()),
              *leader.contentSeconds(clock()), 0.003);
  ASSERT_TRUE(waitFor([&] { return leader.machines().size() == 2; }));
  EXPECT_EQ(leader.machines()[1].name, "Left");

  settings->role = PhShowRole::Off;
  ASSERT_TRUE(waitFor([&] { return show->state() == PhShowGroupState::Off; }));
  EXPECT_NEAR(own(), 0.0, 1e-6);
}

TEST_F(PhShowGroupServerTest, TheOneThatLeadsKeepsItsOwnTime) {
  settings->role = PhShowRole::Leader;
  ASSERT_TRUE(
      waitFor([&] { return show->state() == PhShowGroupState::Leading; }));
  EXPECT_EQ(show->status(), "Leading; nobody follows yet");
  const int64_t now = PhHostClock::now();
  const double own =
      static_cast<double>(now - PhShowClock::contentOrigin()) * 1e-9;
  EXPECT_NEAR(PhShowClock::contentSeconds(now), own, 1e-6);
  EXPECT_NEAR(*show->group()->contentSeconds(now), own, 1e-6);
  ASSERT_EQ(show->machines().size(), 1u);
  EXPECT_TRUE(show->machines()[0].isHere);
}

} // namespace
