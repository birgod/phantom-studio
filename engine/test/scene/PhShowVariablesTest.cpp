// Variables that have the same values on every machine of a show. The other
// machine is a group of its own, by a clock far from this one's.

#include "network/PhShowVariables.hpp"

#include "PhEngine.hpp"
#include "core/PhHostClock.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhNumericValue.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhShowGroupServer.hpp"
#include "network/PhShowGroupSettings.hpp"
#include "network/PhShowPlayback.hpp"
#include "network/PhUdpSocket.hpp"
#include "resource/control/PhVariablesResource.hpp"
#include "settings/PhSettingsServer.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using Settings = PhShowVariables::Settings;

constexpr int64_t kSecond = 1'000'000'000;

// This machine's, but 80 s behind.
int64_t there() { return PhHostClock::now() - 80 * kSecond; }

PhVariablesResource::Setting settingOf(const std::string &name,
                                       const std::string &json) {
  PhVariablesResource::Setting setting;
  setting.name = name;
  setting.value = *phValueFromJson(json);
  return setting;
}

class PhShowVariablesTest : public ::testing::Test {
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
    PhUdpSocket socket;
    socket.bind(PhEndpoint(PhIpAddress::loopback(), 0));
    settings->port = socket.localEndpoint().port();
    settings->machine = "Here";
    values = make();
    key = phShowKey(values->id());
  }
  void TearDown() override {
    other.reset();
    settings->role = PhShowRole::Off;
    waitFor([&] { return show->state() == PhShowGroupState::Off; });
  }

  static std::shared_ptr<PhVariablesResource> make() {
    auto made = std::make_shared<PhVariablesResource>();
    made->setVariables({"level (number 0..1) = 0.5", "tint (color) = [1, 1, 1]",
                        "place (vec3)", "part (text) = \"intro\"", "on (bool)",
                        "list (json)"});
    return made;
  }
  bool waitFor(const std::function<bool()> &done) {
    const auto end = std::chrono::steady_clock::now() + 10s;
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      PhEngine::instance().update();
      std::this_thread::sleep_for(3ms);
    }
    return true;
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
  // What this machine, the leader, is heard to have by the other.
  Settings heard() const {
    for (const PhShowValues &one : other->shared())
      if (one.key == key)
        return PhShowVariables::fromBytes(*one.bytes, 0).value_or(Settings());
    return {};
  }
  void tell(const Settings &said) {
    ASSERT_TRUE(other->share(key, PhShowVariables::toBytes(said)));
  }
  double level() const { return values->value("level").toReal(); }
  std::string json(const std::string &name) const {
    return phValueJson(values->value(name));
  }

  PhShowGroupServer *show = nullptr;
  PhShowGroupSettings *settings = nullptr;
  std::unique_ptr<PhShowGroup> other;
  std::shared_ptr<PhVariablesResource> values;
  uint64_t key = 0;
};

TEST_F(PhShowVariablesTest, EveryKindOfValueArrivesAsItWas) {
  const auto twin = make();
  values->setValue("level", PhVariant(0.1 + 0.2));
  values->setValue("tint", *phValueFromJson("[0.1, 0.2, 0.3, 0.4]"));
  values->setValue("place", *phValueFromJson("[-1.5, 1e-7, 30000]"));
  values->setValue("part", PhVariant(std::string("第2部 \"夜\"\n[1]")));
  values->setValue("on", PhVariant(true));
  values->setValue("list", *phValueFromJson(R"({"a":[1,2.5,null],"b":"x"})"));
  const std::string bytes = PhShowVariables::toBytes(values->settings());
  const auto read = PhShowVariables::fromBytes(bytes, 0);
  ASSERT_TRUE(read);
  EXPECT_EQ(read->size(), 6u);
  twin->follow(*read);
  EXPECT_EQ(phValueJson(twin->current()), phValueJson(values->current()));
  EXPECT_EQ(twin->value("part").toString(), "第2部 \"夜\"\n[1]");
  // Cut short anywhere, it is nothing.
  for (size_t size = 0; size < bytes.size(); ++size)
    ASSERT_FALSE(PhShowVariables::fromBytes(bytes.substr(0, size), 0)) << size;
}

TEST_F(PhShowVariablesTest, AFollowerIsToldWhatTheLeaderSets) {
  values->setValue("part", PhVariant(std::string("one")));
  joinAs(PhShowRole::Leader);
  ASSERT_TRUE(waitFor([&] { return heard().size() == 1; }));
  EXPECT_EQ(heard()[0].value.toString(), "one");
  const int64_t before = PhHostClock::now();
  values->fadeTo("level", PhVariant(1.0), 5.0, PhTweenEasing::EaseInCubic);
  ASSERT_TRUE(waitFor([&] { return heard().size() == 2; }));
  const auto fade = heard()[0];
  EXPECT_EQ(fade.name, "level");
  EXPECT_EQ(fade.seconds, 5.0);
  EXPECT_EQ(fade.easing, PhTweenEasing::EaseInCubic);
  EXPECT_EQ(fade.before.toReal(), 0.5);
  EXPECT_NEAR(static_cast<double>(fade.startNs - before) * 1e-9, 0.0, 0.05);
  values->reset();
  EXPECT_TRUE(waitFor([&] { return heard().empty(); }));
  EXPECT_FALSE(other->shared().empty());

  values->setSharedInShow(false);
  EXPECT_TRUE(waitFor([&] { return other->shared().empty(); }));
}

TEST_F(PhShowVariablesTest, AFollowerHasTheLeadersValuesAndNotItsOwn) {
  values->setValue("on", PhVariant(true));
  joinAs(PhShowRole::Follower);
  goOn(100ms);
  // Until the leader speaks of them they are its own.
  EXPECT_FALSE(values->isFollowing());
  EXPECT_TRUE(values->value("on").toBool());

  tell({settingOf("level", "0.75"), settingOf("part", "\"two\""),
        settingOf("nobody has it", "1"), settingOf("tint", "\"no color\"")});
  ASSERT_TRUE(waitFor([&] { return values->isFollowing(); }));
  EXPECT_EQ(level(), 0.75);
  EXPECT_EQ(values->value("part").toString(), "two");
  EXPECT_FALSE(values->value("on").toBool());
  EXPECT_EQ(json("tint"), phValueJson(values->startValue("tint")));

  const uint64_t changes = values->changesOf("part");
  values->setValue("level", PhVariant(0.1));
  values->fadeTo("level", PhVariant(0.1), 1.0);
  values->setValue("level", PhVariant());
  values->reset();
  EXPECT_EQ(level(), 0.75);
  EXPECT_THROW(values->setValue("none", PhVariant(0.1)), std::invalid_argument);
  tell({settingOf("level", "0.8"), settingOf("part", "\"two\"")});
  EXPECT_TRUE(waitFor([&] { return level() == 0.8; }));
  EXPECT_EQ(values->changesOf("part"), changes);

  // One that is loaded only now.
  const std::string id = values->id();
  values = make();
  values->setId(id);
  EXPECT_TRUE(waitFor([&] { return level() == 0.8; }));
}

TEST_F(PhShowVariablesTest, AFadeIsAsFarAsTheLeaders) {
  joinAs(PhShowRole::Follower);
  auto fade = settingOf("level", "1");
  fade.before = PhVariant(0.0);
  fade.seconds = 4.0;
  fade.startNs = there() - kSecond; // one that comes a second late
  tell({fade});
  ASSERT_TRUE(waitFor([&] { return values->isFading("level"); }));
  for (int i = 0; i < 20; ++i) {
    const double wanted =
        static_cast<double>(there() - fade.startNs) * 1e-9 / 4;
    EXPECT_NEAR(level(), wanted, 0.002);
    // Another that changes does not begin it anew.
    tell({fade, settingOf("on", i % 2 ? "true" : "false")});
    goOn(50ms);
  }
  EXPECT_TRUE(waitFor([&] { return level() == 1.0; }));
}

TEST_F(PhShowVariablesTest, WhatATimelineMovesIsLeftToTheOneHere) {
  joinAs(PhShowRole::Follower);
  tell({settingOf("level", "0.2")});
  ASSERT_TRUE(waitFor([&] { return level() == 0.2; }));
  // The leader's does not.
  values->animate("level", PhVariant(0.9));
  EXPECT_EQ(level(), 0.2);
  auto moved = settingOf("level", "0.3");
  moved.isAnimated = true;
  tell({moved});
  ASSERT_TRUE(waitFor([&] { return level() == 0.3; }));
  for (int i = 0; i < 40; ++i) {
    values->animate("level", PhVariant(0.4 + i * 0.01));
    goOn(10ms);
    ASSERT_EQ(level(), 0.4 + i * 0.01);
  }
  // Both stand now, and the leader's word is the last.
  EXPECT_TRUE(waitFor([&] { return level() == 0.3; }));
}

TEST_F(PhShowVariablesTest, WithoutItsLeaderAFollowerGoesOnWithWhatItHas) {
  values->setResetWhenStopped(false);
  joinAs(PhShowRole::Follower);
  tell({settingOf("level", "0.75")});
  ASSERT_TRUE(waitFor([&] { return level() == 0.75; }));
  other.reset();
  ASSERT_TRUE(waitFor([&] { return !values->isFollowing(); }));
  EXPECT_EQ(level(), 0.75);
  values->setValue("level", PhVariant(0.1));
  EXPECT_EQ(level(), 0.1);
}

} // namespace
