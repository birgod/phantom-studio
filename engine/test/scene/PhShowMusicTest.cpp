// Music that is as far on every machine of a show. The other machine is a group
// of its own, by a clock far from this one's.

#include "network/PhShowMusic.hpp"

#include "PhEngine.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/device/PhNullAudioBackend.hpp"
#include "core/PhHostClock.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhShowGroupServer.hpp"
#include "network/PhShowGroupSettings.hpp"
#include "network/PhShowPlayback.hpp"
#include "network/PhShowVariables.hpp"
#include "network/PhUdpSocket.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using Told = PhShowMusic::Told;

constexpr int64_t kSecond = 1'000'000'000;

// This machine's, but 80 s behind.
constexpr int64_t kBehind = 80 * kSecond;
int64_t there() { return PhHostClock::now() - kBehind; }

class PhShowMusicTest : public ::testing::Test {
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
    audio = PhEngine::instance().findSubsystem<PhAudioServer>();
    ASSERT_NE(audio, nullptr);
    audio->registerBackend(std::make_shared<PhNullAudioBackend>());
    audio->setOutputDeviceId(
        PhAudioServer::makeDeviceId(PhNullAudioBackend::kName));
    device = static_cast<PhNullAudioDevice *>(audio->outputDevice());
    ASSERT_NE(device, nullptr);
    pumpedTo = PhHostClock::now();
    settings = PhSettingsServer::section<PhShowGroupSettings>();
    PhUdpSocket socket;
    socket.bind(PhEndpoint(PhIpAddress::loopback(), 0));
    settings->port = socket.localEndpoint().port();
    settings->machine = "Here";
    audio->music().stop();
    audio->music().setTempo(120.0);
    audio->music().seek(0.0);
  }
  void TearDown() override {
    other.reset();
    settings->role = PhShowRole::Off;
    waitFor([&] { return show->state() == PhShowGroupState::Off; });
    audio->music().stop();
  }

  // The sound goes with the time, as a device's does.
  bool waitFor(const std::function<bool()> &done) {
    constexpr int kBlock = 128;
    const int64_t block = kBlock * kSecond / device->format().sampleRate;
    const auto end = std::chrono::steady_clock::now() + 10s;
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      for (; pumpedTo < PhHostClock::now(); pumpedTo += block)
        device->pump(kBlock);
      PhEngine::instance().update();
      std::this_thread::sleep_for(2ms);
    }
    return true;
  }
  // Where music told of is by now, in quarters. The sound is no further than it
  // was last taken to, and stands still while a busy machine leaves the test
  // waiting.
  double quarterOf(const Told &told) const {
    const int64_t now = std::min(PhHostClock::now(), pumpedTo) - kBehind;
    return told.quarter +
           static_cast<double>(now - told.atNs) * 1e-9 * told.tempo / 60.0;
  }
  void goOn(std::chrono::milliseconds time) {
    const auto end = std::chrono::steady_clock::now() + time;
    waitFor([&] { return std::chrono::steady_clock::now() > end; });
  }
  // This machine as one, the other as the other.
  void joinAs(PhShowRole role) {
    const bool leads = role == PhShowRole::Leader;
    PhShowGroup::Options options;
    options.role = leads ? PhShowRole::Follower : PhShowRole::Leader;
    options.name = "There";
    options.passphrase = "swan";
    options.port = settings->port;
    options.clock = there;
    other = std::make_unique<PhShowGroup>(std::move(options));
    settings->role = role;
    ASSERT_TRUE(waitFor([&] {
      return (leads ? other->state() : show->state()) ==
             PhShowGroupState::Following;
    })) << show->status()
        << other->problem();
  }
  // What the other hears of this one, the leader, on its own clock.
  std::optional<Told> heard() const {
    for (const PhShowValues &one : other->shared())
      if (one.key == PhShowMusic::key())
        if (auto told = PhShowMusic::fromBytes(*one.bytes)) {
          const int64_t now = there();
          told->atNs -= other->leaderTime(now) - now;
          return told;
        }
    return std::nullopt;
  }
  void tell(const Told &told) {
    ASSERT_TRUE(other->share(PhShowMusic::key(), PhShowMusic::toBytes(told)));
  }

  PhShowGroupServer *show = nullptr;
  PhShowGroupSettings *settings = nullptr;
  PhAudioServer *audio = nullptr;
  PhNullAudioDevice *device = nullptr;
  int64_t pumpedTo = 0;
  std::unique_ptr<PhShowGroup> other;
};

TEST_F(PhShowMusicTest, WhatIsToldArrivesAsItWas) {
  const Told told{true, 12.5, 1234567890123, 98.6, 7, 8};
  const std::string bytes = PhShowMusic::toBytes(told);
  EXPECT_EQ(PhShowMusic::fromBytes(bytes), told);
  for (size_t size = 0; size < bytes.size(); ++size)
    ASSERT_FALSE(PhShowMusic::fromBytes(bytes.substr(0, size))) << size;
  // Neither is taken for the other.
  EXPECT_FALSE(PhShowVariables::fromBytes(bytes, 0));
  EXPECT_FALSE(PhShowMusic::fromBytes(PhShowVariables::toBytes({})));
}

TEST_F(PhShowMusicTest, AFollowerHearsWhereTheLeaderIs) {
  PhMusicalClock &music = audio->music();
  joinAs(PhShowRole::Leader);
  goOn(200ms);
  EXPECT_FALSE(heard()) << "it has played nothing yet";
  music.setTempo(140.0);
  music.setTimeSignature(3, 4);
  music.play();
  ASSERT_TRUE(waitFor([&] { return heard().has_value(); }));
  goOn(500ms);
  EXPECT_TRUE(heard()->playing);
  EXPECT_EQ(heard()->tempo, 140.0);
  EXPECT_EQ(heard()->beatsPerBar, 3);
  EXPECT_NEAR(quarterOf(*heard()), music.position(), 0.05);
  music.seek(40.0);
  ASSERT_TRUE(waitFor([&] { return heard()->quarter > 39.0; }));
  EXPECT_NEAR(quarterOf(*heard()), music.position(), 0.05);
  music.stop();
  EXPECT_TRUE(waitFor([&] { return !heard()->playing; }));
  music.setTimeSignature(4, 4);
}

TEST_F(PhShowMusicTest, AFollowersMusicGoesWithTheLeaders) {
  PhMusicalClock &music = audio->music();
  music.play();
  joinAs(PhShowRole::Follower);
  goOn(100ms);
  // Until the leader speaks of it, it is its own.
  EXPECT_TRUE(music.isPlaying());
  EXPECT_EQ(music.tempo(), 120.0);

  Told told{true, 16.0, there() - kSecond, 90.0, 6, 8};
  tell(told);
  ASSERT_TRUE(waitFor([&] { return music.beatsPerBar() == 6; }));
  for (int i = 0; i < 20; ++i) {
    goOn(50ms);
    ASSERT_NEAR(music.position(), quarterOf(told), 0.05);
  }
  EXPECT_NEAR(music.tempo(), 90.0, 3.0);
  // What is set here does not stay.
  music.seek(0.0);
  EXPECT_TRUE(waitFor([&] { return music.position() > 16.0; }));

  told = {false, 24.0, there(), 90.0, 4, 4};
  tell(told);
  ASSERT_TRUE(waitFor([&] { return !music.isPlaying(); }));
  EXPECT_NEAR(music.position(), 24.0, 1e-6);

  // One that is about to begin begins with it.
  told = {true, 0.0, there() + kSecond / 2, 120.0, 4, 4};
  tell(told);
  ASSERT_TRUE(waitFor([&] { return music.isPlaying(); }));
  goOn(600ms);
  EXPECT_NEAR(music.position(), quarterOf(told), 0.05);

  // Without its leader it goes on.
  other.reset();
  goOn(300ms);
  EXPECT_TRUE(music.isPlaying());
}

} // namespace
