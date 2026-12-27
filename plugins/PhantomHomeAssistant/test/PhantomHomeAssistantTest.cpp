#include <PhEngine.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGraphValue.hpp>
#include <settings/PhCredentialSettings.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhFakeHomeAssistant.hpp"
#include "PhFakeSignIn.hpp"
#include "PhHomeAssistant.hpp"
#include "PhHomeAssistantNodes.hpp"
#include "PhHomeAssistantResource.hpp"
#include <PhEngineConfig.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

using namespace std::chrono_literals;

namespace {

using Clock = std::chrono::steady_clock;
using Is = PhHomeAssistantAnswer::Is;
using Texts = std::vector<std::string>;

bool eventually(const std::function<bool()> &is,
                std::chrono::milliseconds timeout = 5s) {
  const auto end = Clock::now() + timeout;
  while (!is()) {
    if (Clock::now() > end)
      return false;
    std::this_thread::sleep_for(2ms);
  }
  return true;
}

PhArchive json(const char *text) { return PhArchive::fromJson(text); }

PhHomeAssistantState state(const char *entity, const char *is,
                           const char *attributes = "{}") {
  return {entity, is, json(attributes)};
}

struct HomeFixture : ::testing::Test {
  PhSettingsServer settings;
  PhFakeHomeAssistant server;
  std::shared_ptr<PhHomeAssistantResource> home =
      std::make_shared<PhHomeAssistantResource>();

  void SetUp() override {
    settings.initialize();
    secret("good");
    home->setUrl(server.url());
    home->setCredential("home");
  }
  void TearDown() override {
    while (home->isEnabled())
      home->disable();
    home.reset();
    server.stop();
    settings.finalize();
  }

  static void secret(const std::string &token) {
    PhSettingsServer::section<PhCredentialSettings>()->secrets["home"] = token;
  }
  bool isConnected() const { return home->isStreaming(); }
  std::string said() const { return home->status().message; }
  // Until it knows what there is.
  void connect() {
    server.set("sun.sun", "above_horizon");
    server.start();
    home->enable();
    ASSERT_TRUE(eventually([&] {
      return isConnected() && home->find("sun.sun") &&
             !home->actionOptions().empty();
    })) << said();
  }

  // The states `listener` hears of, once there are `count` and a moment for
  // more; "gone" for none.
  static Texts heard(PhHomeAssistantListener &listener, size_t count) {
    Texts all;
    const auto take = [&] {
      for (const auto &news : listener.take())
        all.push_back(news.state ? news.state->state : "gone");
      return all.size() >= count;
    };
    eventually(take, count > 0 ? 5s : 0ms);
    std::this_thread::sleep_for(50ms);
    take();
    return all;
  }
};

bool pulsed(PhGraphNode &node, const char *name, uint64_t &seen) {
  return std::exchange(seen, node.findOutput(name)->revision()) != seen;
}

} // namespace

// ── The messages ───────────────────────────────────────────────────────────

TEST(PhHomeAssistant, AnAddressIsReadAsABrowserHasIt) {
  const auto socket = [](const char *url) {
    return phHomeAssistantAddress(url).socket;
  };
  EXPECT_EQ(socket("http://192.168.1.10:8123"),
            "ws://192.168.1.10:8123/api/websocket");
  EXPECT_EQ(socket(" HTTP://home.local:8123/lovelace/0?edit=1 "),
            "ws://home.local:8123/api/websocket");
  EXPECT_EQ(socket("https://home.example.com"),
            "wss://home.example.com/api/websocket");
  EXPECT_EQ(socket("192.168.1.10"), "ws://192.168.1.10:8123/api/websocket");
  EXPECT_EQ(socket("home.local:80/"), "ws://home.local:80/api/websocket");
  EXPECT_EQ(socket("[fe80::1]"), "ws://[fe80::1]:8123/api/websocket");
  for (const char *bad :
       {"", "http://", "ftp://a", "http://a b", "http://me:secret@home"})
    EXPECT_EQ(socket(bad), "") << bad;
  EXPECT_EQ(phHomeAssistantAddress("https://a/b").origin, "https://a");
}

TEST(PhHomeAssistant, OneThatIsFoundSaysWhereItIs) {
  PhMdnsFound found{"Home",
                    "home.local",
                    *PhIpAddress::fromString("192.168.1.10"),
                    8123,
                    {"internal_url=https://ha.example:8443/", "base_url=x"}};
  EXPECT_EQ(phHomeAssistantUrl(found), "https://ha.example:8443");
  found.text = {"internal_url=", "base_url=http://10.0.0.2:8123"};
  EXPECT_EQ(phHomeAssistantUrl(found), "http://10.0.0.2:8123");
  found.text = {"internal_url=ftp://a b", "base_url="};
  EXPECT_EQ(phHomeAssistantUrl(found), "http://192.168.1.10:8123");
  found.port = 0;
  EXPECT_EQ(phHomeAssistantUrl(found), "");
}

TEST(PhHomeAssistant, AStateIsWhatItMeans) {
  EXPECT_EQ(state("switch.fan", "on").value(), PhArchive(true));
  EXPECT_EQ(state("binary_sensor.door", "off").value(), PhArchive(false));
  // On, but it could be playing just as well.
  EXPECT_EQ(state("media_player.tv", "on").value(), PhArchive("on"));
  EXPECT_EQ(
      state("sensor.heat", "21.5", R"({"unit_of_measurement": "°C"})").value(),
      PhArchive(21.5));
  EXPECT_EQ(state("sensor.count", "3", R"({"state_class": "total"})").value(),
            PhArchive(3.0));
  EXPECT_EQ(state("input_number.level", "7").value(), PhArchive(7.0));
  EXPECT_EQ(state("input_text.code", "0042").value(), PhArchive("0042"));
  EXPECT_TRUE(state("switch.fan", "unavailable").value().isNull());
  EXPECT_TRUE(state("event.bell", "unknown").value().isNull());

  const auto player =
      state("media_player.tv", "idle",
            R"({"volume_level": 0.4, "friendly_name": "Telly"})");
  EXPECT_EQ(player.value("volume_level"), PhArchive(0.4));
  EXPECT_TRUE(player.value("media_title").isNull());
  EXPECT_EQ(player.name(), "Telly");
  EXPECT_EQ(state("sun.sun", "x").name(), "sun.sun");
  EXPECT_TRUE(state("media_player.tv", "unavailable", R"({"volume_level": 1})")
                  .value("volume_level")
                  .isNull());
}

TEST(PhHomeAssistant, ChangesAreBroughtIn) {
  PhHomeAssistantStates states;
  EXPECT_EQ(phHomeAssistantApply(json(R"({"a": {
                "switch.fan": {"s": "off", "a": {"x": 1, "y": 2}, "lc": 1.5},
                "sun.sun": {"s": "up", "a": {}}}})"),
                                 states),
            (Texts{"switch.fan", "sun.sun"}));
  const auto before = states.at("switch.fan");
  EXPECT_EQ(phHomeAssistantApply(json(R"({"r": ["sun.sun", "no.such"], "c": {
                "switch.fan": {"+": {"s": "on", "a": {"z": 3}, "lu": 2},
                               "-": {"a": ["x"]}},
                "no.such": {"+": {"s": "on"}}}})"),
                                 states),
            (Texts{"sun.sun", "switch.fan"}));
  EXPECT_EQ(states.size(), 1u);
  EXPECT_EQ(states.at("switch.fan")->state, "on");
  EXPECT_EQ(states.at("switch.fan")->attributes, json(R"({"y": 2, "z": 3})"));
  EXPECT_EQ(before->state, "off") << "somebody may be reading it";
  // What makes no sense changes nothing.
  for (const char *odd : {"null", "[]", R"({"a": 1, "r": {}, "c": []})",
                          R"({"c": {"switch.fan": 3}})"})
    phHomeAssistantApply(json(odd), states);
  EXPECT_EQ(states.at("switch.fan")->state, "on");
}

TEST(PhHomeAssistant, AnActionIsWritten) {
  std::string why;
  EXPECT_EQ(phHomeAssistantCallMessage(
                {" Switch.Turn_On ", {"switch.a", "switch.b"}}, false, why),
            json(R"({"type": "call_service", "domain": "switch",
                     "service": "turn_on",
                     "target": {"entity_id": ["switch.a", "switch.b"]}})"));
  EXPECT_EQ(phHomeAssistantCallMessage(
                {"weather.get_forecasts", {}, json(R"({"type": "daily"})")},
                true, why),
            json(R"({"type": "call_service", "domain": "weather",
                     "service": "get_forecasts",
                     "service_data": {"type": "daily"},
                     "return_response": true})"));
  EXPECT_EQ(why, "");
  for (const char *bad : {"", "switch", "switch.", ".on", "a.b.c"}) {
    why.clear();
    EXPECT_TRUE(phHomeAssistantCallMessage({bad}, false, why).isNull()) << bad;
    EXPECT_NE(why, "") << bad;
  }
  EXPECT_EQ(phHomeAssistantEntities(" Switch.A,switch.b\nswitch.a , "),
            (Texts{"switch.a", "switch.b"}));
}

TEST(PhHomeAssistant, AnEventIsMatchedByWhatItHas) {
  const auto matches = [](const char *data, const char *wanted) {
    return phHomeAssistantMatches(json(data), json(wanted));
  };
  const char *data = R"({"command": "on", "args": {"level": 5, "of": [1, 2]}})";
  EXPECT_TRUE(matches(data, "{}"));
  EXPECT_TRUE(matches(data, R"({"command": "on"})"));
  EXPECT_TRUE(matches(data, R"({"args": {"level": 5.0}})"));
  EXPECT_TRUE(matches(data, R"({"args": {"of": [1, 2]}})"));
  EXPECT_FALSE(matches(data, R"({"command": "off"})"));
  EXPECT_FALSE(matches(data, R"({"command": "on", "more": null})"));
  EXPECT_FALSE(matches(data, R"({"args": {"level": "5"}})"));
  EXPECT_FALSE(matches(data, R"({"command": {"on": 1}})"));
}

TEST(PhHomeAssistant, LocksAndAlarmsAreKnownWhereverTheyAreNamed) {
  EXPECT_TRUE(phHomeAssistantIsSecurity({"lock.unlock"}));
  EXPECT_TRUE(phHomeAssistantIsSecurity({" LOCK.unlock"}));
  EXPECT_TRUE(
      phHomeAssistantIsSecurity({"alarm_control_panel.alarm_disarm", {}}));
  EXPECT_TRUE(
      phHomeAssistantIsSecurity({"homeassistant.toggle", {"lock.door"}}));
  for (const char *data : {R"({"entity_id": "switch.a, Lock.door"})",
                           R"({"entity_id": ["switch.a", "lock.door"]})"})
    EXPECT_TRUE(
        phHomeAssistantIsSecurity({"homeassistant.toggle", {}, json(data)}))
        << data;
  EXPECT_FALSE(phHomeAssistantIsSecurity(
      {"switch.toggle", {"switch.lock"}, json(R"({"entity_id": 3})")}));
}

// ── The connection ─────────────────────────────────────────────────────────

TEST_F(HomeFixture, WhatThereIsIsOffered) {
  server.set("switch.fan", "on", json(R"({"friendly_name": "Fan\tbig"})"));
  connect();
  EXPECT_EQ(home->entityOptions(),
            "sun.sun\nswitch.fan\tFan big (switch.fan)\n");
  EXPECT_EQ(home->entityOptions("switch"),
            "switch.fan\tFan big (switch.fan)\n");
  EXPECT_EQ(home->entityOptions("homeassistant"), home->entityOptions());
  EXPECT_EQ(home->attributeOptions("switch.fan"), "friendly_name\n");
  EXPECT_NE(home->actionOptions().find("switch.turn_on\tTurn on"),
            std::string::npos);
  EXPECT_EQ(home->value("Switch.Fan", "").toBool(), true);
  EXPECT_FALSE(home->value("switch.none", "").isValid());
  EXPECT_NE(home->entityError("switch.none"), "");
  EXPECT_EQ(home->entityError("switch.fan"), "");
  EXPECT_EQ(home->serverVersion(), "2026.12.3");
  EXPECT_NE(said().find("2026.12.3, not encrypted"), std::string::npos)
      << said();
}

TEST_F(HomeFixture, OthersOnTheNetworkAreOffered) {
  // On the loopback only: a test is nobody else's business.
  const PhIpAddress loopback = PhIpAddress::loopback();
  PhMdnsAdvertiser one({{"My\nHome",
                         "_home-assistant._tcp",
                         8123,
                         {"internal_url=http://10.1.2.3:8123"}}},
                       loopback);
  if (!eventually([&] { return one.isAnnounced(); }))
    GTEST_SKIP() << "no multicast on the loopback here";
  std::this_thread::sleep_for(50ms);
  if (phMdnsFind("_home-assistant._tcp", 300ms, {}, loopback).empty())
    GTEST_SKIP() << "no multicast on the loopback here";
  home->setTestNetwork(loopback);
  const auto before = Clock::now();
  EXPECT_EQ(home->urlOptions(), "") << "nobody waits for it";
  EXPECT_LT(Clock::now() - before, 500ms);
  EXPECT_TRUE(eventually([&] {
    return home->urlOptions() ==
           "http://10.1.2.3:8123\tMy Home (http://10.1.2.3:8123)\n";
  })) << home->urlOptions();

  // One that goes while it looks does not wait for it.
  auto other = std::make_shared<PhHomeAssistantResource>();
  other->setTestNetwork(loopback);
  other->urlOptions();
  const auto leaving = Clock::now();
  other.reset();
  EXPECT_LT(Clock::now() - leaving, 500ms);
}

TEST_F(HomeFixture, EveryChangeIsHeardInOrder) {
  server.set("sensor.n", "start");
  connect();
  auto listener = home->listen("sensor.n");
  auto other = home->listen("sensor.other");
  EXPECT_EQ(heard(*listener, 1), Texts{"start"});
  Texts expected;
  for (int i = 0; i < 300; ++i) {
    expected.push_back(std::to_string(i));
    server.set("sensor.n", expected.back());
  }
  EXPECT_EQ(heard(*listener, expected.size()), expected);
  server.remove("sensor.n");
  EXPECT_EQ(heard(*listener, 1), Texts{"gone"});
  EXPECT_EQ(heard(*other, 0), Texts{});
}

TEST_F(HomeFixture, ALostConnectionIsMadeAgain) {
  server.set("switch.a", "on");
  server.set("switch.b", "on");
  connect();
  auto a = home->listen("switch.a");
  auto b = home->listen("switch.b");
  ASSERT_EQ(heard(*a, 1), Texts{"on"});
  ASSERT_EQ(heard(*b, 1), Texts{"on"});
  server.dropClients();
  ASSERT_TRUE(eventually([&] { return !isConnected(); }));
  EXPECT_FALSE(home->callAction("switch.toggle", "switch.a", PhVariant()));
  // While it is away one changes and the other goes.
  server.set("switch.a", "off");
  server.remove("switch.b");
  ASSERT_TRUE(eventually([&] { return isConnected(); })) << said();
  EXPECT_EQ(heard(*a, 1), Texts{"off"});
  EXPECT_EQ(heard(*b, 1), Texts{"gone"});
  EXPECT_TRUE(server.calls().empty()) << "it is not done later";
}

TEST_F(HomeFixture, ARefusedTokenIsNotTriedOnAndOn) {
  secret("bad");
  server.start();
  home->enable();
  ASSERT_TRUE(eventually([&] {
    return said().find("refuses the access token") != std::string::npos;
  })) << said();
  std::this_thread::sleep_for(1500ms);
  EXPECT_EQ(server.logins(), 1);
  EXPECT_EQ(home->status().actions, (Texts{"signIn", "reconnect"}));
  secret(" good\n"); // as it was pasted
  home->reconnect();
  EXPECT_TRUE(eventually([&] { return isConnected(); })) << said();
}

TEST_F(HomeFixture, AnOldOneIsNotTriedOnAndOn) {
  server.knowsEntities = false;
  server.start();
  home->enable();
  ASSERT_TRUE(eventually([&] {
    return said().find("2022.4") != std::string::npos;
  })) << said();
  std::this_thread::sleep_for(1500ms);
  EXPECT_EQ(server.logins(), 1);
}

TEST_F(HomeFixture, ItSaysWhatItNeeds) {
  home->setUrl("not an address");
  home->enable();
  EXPECT_TRUE(eventually(
      [&] { return said().find("in a browser") != std::string::npos; }));
  EXPECT_EQ(home->status().severity, PhSeverity::Info);
  home->setUrl(server.url());
  home->setCredential("");
  EXPECT_TRUE(eventually(
      [&] { return said().find("access token") != std::string::npos; }));
  home->setCredential("other");
  EXPECT_TRUE(
      eventually([&] { return home->status().severity == PhSeverity::Error; }));
  EXPECT_EQ(server.logins(), 0);
}

TEST_F(HomeFixture, AnActionIsAnswered) {
  connect();
  auto answer = home->call({"switch.turn_on", {"switch.fan"}}, 5s);
  EXPECT_EQ(answer.is, Is::Done) << answer.error;
  EXPECT_TRUE(answer.response.isNull());
  ASSERT_EQ(server.calls().size(), 1u);
  EXPECT_EQ(server.calls()[0],
            json(R"({"type": "call_service", "domain": "switch",
                     "service": "turn_on",
                     "target": {"entity_id": ["switch.fan"]}})"));
  answer = home->call({"weather.get_forecasts"}, 5s);
  EXPECT_EQ(answer.response, json(R"({"sunny": true})")) << answer.error;
  answer = home->call({"switch.broken"}, 5s);
  EXPECT_EQ(answer.is, Is::Failed);
  EXPECT_EQ(answer.error, "The device is broken");
  EXPECT_EQ(home->call({"nonsense"}, 5s).is, Is::Failed);
}

TEST_F(HomeFixture, WaitingForAnActionEnds) {
  EXPECT_EQ(home->call({"switch.toggle"}, 5s).is, Is::NotSent);
  connect();
  server.setAnswers(false);
  EXPECT_EQ(home->call({"switch.toggle"}, 50ms).is, Is::Failed);

  const auto waits = [&](std::stop_token stop = {}) {
    const size_t before = server.calls().size();
    auto answer = std::async(std::launch::async, [this, stop] {
      return home->call({"switch.toggle"}, 60s, stop);
    });
    eventually([&] { return server.calls().size() > before; });
    return answer;
  };
  std::stop_source stop;
  auto stopped = waits(stop.get_token());
  stop.request_stop();
  EXPECT_EQ(stopped.get().is, Is::Failed);

  auto lost = waits();
  server.dropClients();
  ASSERT_EQ(lost.wait_for(5s), std::future_status::ready);
  EXPECT_NE(lost.get().error.find("may have been done"), std::string::npos);
}

TEST_F(HomeFixture, LocksAreLeftAloneUnlessAllowed) {
  connect();
  EXPECT_FALSE(home->callAction("lock.unlock", "lock.door", PhVariant()));
  const auto answer = home->call({"homeassistant.toggle", {"lock.door"}}, 5s);
  EXPECT_EQ(answer.is, Is::Failed);
  EXPECT_NE(answer.error.find("allowSecurityActions"), std::string::npos);
  EXPECT_TRUE(server.calls().empty());
  home->setAllowSecurityActions(true);
  EXPECT_EQ(home->call({"lock.unlock", {"lock.door"}}, 5s).is, Is::Done);
}

// Home Assistant refuses a message whose id is not above the last one's.
TEST_F(HomeFixture, ManyThreadsMayAskAtOnce) {
  connect();
  std::vector<std::jthread> threads;
  std::atomic<int> done = 0;
  for (int t = 0; t < 8; ++t)
    threads.emplace_back([&] {
      for (int i = 0; i < 50; ++i)
        done += home->call({"switch.toggle"}, 10s).is == Is::Done;
    });
  threads.clear();
  EXPECT_EQ(done, 400);
  EXPECT_EQ(server.reusedIds(), 0);
}

TEST_F(HomeFixture, ScriptsSayWhatTheyHave) {
  connect();
  EXPECT_TRUE(home->callAction("switch.turn_on", "switch.a, switch.b",
                               *phValueFromJson(R"({"x": 1})")));
  EXPECT_TRUE(home->callAction("switch.turn_on", "", PhVariant(R"({"x": 2})")));
  EXPECT_FALSE(home->callAction("switch.turn_on", "", PhVariant("[1]")));
  ASSERT_TRUE(eventually([&] { return server.calls().size() == 2; }));
  EXPECT_EQ(server.calls()[0]["service_data"], json(R"({"x": 1})"));
  EXPECT_EQ(server.calls()[0]["target"]["entity_id"].size(), 2u);
  EXPECT_EQ(server.calls()[1]["service_data"], json(R"({"x": 2})"));
}

TEST_F(HomeFixture, WhatIsAskedLastIsSentBeforeItLeaves) {
  connect();
  for (int i = 0; i < 50; ++i)
    EXPECT_TRUE(home->callAction("switch.turn_off", "switch.a", PhVariant()));
  home->disable();
  EXPECT_TRUE(eventually([&] { return server.calls().size() == 50; }));
}

TEST_F(HomeFixture, OneThatFallsSilentIsLeft) {
  home->setTestPace(200ms, 500ms);
  connect();
  // Asked, and answering, it is kept.
  ASSERT_TRUE(eventually([&] { return server.pings() >= 3; }));
  EXPECT_TRUE(isConnected());
  server.setSilent(true);
  ASSERT_TRUE(eventually([&] { return !isConnected(); }));
  EXPECT_NE(said().find("no longer answers"), std::string::npos) << said();
}

TEST_F(HomeFixture, ASilentOneDoesNotHoldAStop) {
  server.setSilent(true);
  server.start();
  home->enable();
  std::this_thread::sleep_for(200ms);
  const auto start = Clock::now();
  home->disable();
  EXPECT_LT(Clock::now() - start, 2s);
}

TEST_F(HomeFixture, ASilentOneDoesNotHoldAChange) {
  PhFakeHomeAssistant silent;
  silent.setSilent(true);
  silent.start();
  server.start();
  home->setUrl(silent.url());
  home->enable();
  std::this_thread::sleep_for(200ms);
  const auto start = Clock::now();
  home->setUrl(server.url());
  EXPECT_TRUE(eventually([&] { return isConnected(); })) << said();
  EXPECT_LT(Clock::now() - start, 2s);
  home->disable();
}

// ── Signing in ─────────────────────────────────────────────────────────────

struct SignInFixture : HomeFixture {
  PhFakeSignIn fake;
  // An engine too, as it is what writes the secret: not to the settings of
  // whoever runs this.
  std::filesystem::path folder =
      std::filesystem::temp_directory_path() /
      ("PhSignInTest_" + std::to_string(std::random_device{}()));

  void TearDown() override {
    HomeFixture::TearDown();
    PhEngine::instance().finalize();
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
  }
  void SetUp() override {
    PhEngineConfig config;
    config.userDir = folder.string();
    config.safeMode = true; // none of the machine's plugins
    config.display = PhEngineDisplay::Off;
    config.gpu = PhEngineGpu::Off;
    ASSERT_TRUE(PhEngine::instance().initialize(config));
    HomeFixture::SetUp();
    PhSettingsServer::section<PhCredentialSettings>()->secrets.clear();
    home->setUrl(fake.url() + "/lovelace/0");
  }
  // The page's address.
  std::string begin() {
    const PhArchive answer = PhArchive::fromJson(home->signIn());
    EXPECT_TRUE(answer.value("ok", false)) << answer.value("error", "");
    EXPECT_EQ(home->status().actions, Texts{"cancelSignIn"});
    return answer.value("url", "");
  }
  static std::string kept() {
    PhEngine::instance().update(); // it is written on the main thread
    return phSecret("home").value_or("");
  }
};

TEST_F(SignInFixture, GetsATokenThatLasts) {
  home->enable();
  ASSERT_TRUE(eventually([&] {
    return said().find("Sign In") != std::string::npos;
  })) << said();
  const std::string page = begin();
  ASSERT_TRUE(page.starts_with(fake.url() + "/auth/authorize?")) << page;
  // Home Assistant wants the two to have one address.
  auto query = PhFakeSignIn::fields(page.substr(page.find('?') + 1));
  EXPECT_EQ(query["client_id"], query["redirect_uri"]);
  std::this_thread::sleep_for(1200ms); // the device tries again meanwhile
  EXPECT_EQ(home->status().actions, Texts{"cancelSignIn"}) << said();

  EXPECT_EQ(PhFakeSignIn::comeBack(page, "code=right"), 200);
  // Even before the secret is written, which the main thread does.
  ASSERT_TRUE(eventually([&] { return isConnected(); })) << said();
  EXPECT_EQ(fake.logins(), (Texts{"short", "lasting"}));
  EXPECT_EQ(kept(), "lasting");
  EXPECT_EQ(fake.asked()["client_id"], query["client_id"]);
  EXPECT_FALSE(fake.asked()["code_verifier"].empty());
  EXPECT_TRUE(
      fake.wish().value("client_name", "").starts_with("PhantomStudio"));
  EXPECT_GE(fake.wish().value("lifespan", 0), 3650);
  // The browser's own is over.
  EXPECT_EQ(fake.revoked(), Texts{"session"});
  home->reconnect();
  EXPECT_TRUE(eventually([&] { return fake.logins().size() == 3; }));
  EXPECT_EQ(fake.logins().back(), "lasting");
}

TEST_F(SignInFixture, WorksBeforeAnythingUsesTheAsset) {
  EXPECT_EQ(PhFakeSignIn::comeBack(begin(), "code=right"), 200);
  ASSERT_TRUE(eventually([&] {
    return home->status().severity == PhSeverity::Ok;
  })) << said();
  EXPECT_EQ(kept(), "lasting");
}

TEST_F(SignInFixture, SaysWhyThereIsNoToken) {
  const auto says = [&](const char *what) {
    EXPECT_TRUE(eventually([&] {
      return home->status().severity == PhSeverity::Error &&
             said().find(what) != std::string::npos;
    })) << what
        << " is not in " << said();
    EXPECT_EQ(home->status().actions, Texts{"signIn"});
  };
  PhFakeSignIn::comeBack(begin(), "error=access_denied");
  says("declined");
  PhFakeSignIn::comeBack(begin(), "code=wrong");
  says("Invalid code");
  EXPECT_TRUE(fake.revoked().empty());
  fake.givesTokens = false;
  PhFakeSignIn::comeBack(begin(), "code=right");
  says("Not today");
  EXPECT_EQ(fake.revoked(), Texts{"session"}) << "it is over all the same";
  EXPECT_EQ(kept(), "");

  const auto refused = [&] {
    return PhArchive::fromJson(home->signIn()).value("error", "");
  };
  home->setCredential("");
  EXPECT_NE(refused().find("credential"), std::string::npos);
  home->setUrl("not an address");
  EXPECT_NE(refused().find("URL"), std::string::npos);
}

TEST_F(SignInFixture, CanBeLeft) {
  const PhDiagnostic before = home->status();
  const std::string first = begin();
  const std::string second = begin();
  EXPECT_EQ(PhFakeSignIn::comeBack(first, "code=right"), 0) << "it is over";
  const auto start = Clock::now();
  home->cancelSignIn();
  EXPECT_LT(Clock::now() - start, 1s);
  EXPECT_EQ(home->status(), before);
  EXPECT_EQ(PhFakeSignIn::comeBack(second, "code=right"), 0);
  // With the asset gone, nobody waits.
  begin();
  const auto leaving = Clock::now();
  home = std::make_shared<PhHomeAssistantResource>();
  EXPECT_LT(Clock::now() - leaving, 1s);
  EXPECT_TRUE(fake.logins().empty());
}

TEST_F(SignInFixture, AConnectionGoesOnMeanwhile) {
  secret("lasting");
  home->enable();
  ASSERT_TRUE(eventually([&] { return isConnected(); })) << said();
  const PhDiagnostic before = home->status();
  PhFakeSignIn::comeBack(begin(), "error=access_denied");
  EXPECT_TRUE(eventually([&] { return home->status() == before; })) << said();
  EXPECT_TRUE(isConnected());
  EXPECT_EQ(fake.logins().size(), 1u);
  EXPECT_EQ(kept(), "lasting");
}

// ── The nodes ──────────────────────────────────────────────────────────────

struct StateNodeFixture : HomeFixture {
  PhHomeAssistantStateNode node;
  uint64_t seen = 0;

  void follow(const std::string &entity, const std::string &attribute = {}) {
    node.setHome(PhRef<PhHomeAssistantResource>(home));
    node.setEntity(entity);
    node.setAttribute(attribute);
    node.startNode();
    seen = node.findOutput("changed")->revision();
  }
  void TearDown() override {
    node.stopNode();
    node.setHome({});
    HomeFixture::TearDown();
  }
  std::string text(const char *output) {
    return phValueText(node.findOutput(output)->value());
  }
  // Steps until `output` says this; how often it fired on the way.
  int until(const char *output, const std::string &is) {
    int fired = 0;
    EXPECT_TRUE(eventually([&] {
      node.process();
      fired += pulsed(node, "changed", seen);
      return text(output) == is;
    })) << output
        << " is " << text(output) << ", not " << is;
    return fired;
  }
};

TEST_F(StateNodeFixture, FiresWhenItIsAnother) {
  server.set("switch.fan", "off", json(R"({"watts": 3})"));
  connect();
  follow("switch.fan");
  EXPECT_EQ(until("text", "off"), 0) << "it was that before";
  EXPECT_EQ(text("value"), "false");
  EXPECT_EQ(text("attributes"), R"({"watts":3})");
  EXPECT_EQ(text("available"), "true");
  EXPECT_EQ(text("error"), "");
  // Only something else about it.
  server.set("switch.fan", "off", json(R"({"watts": 4})"));
  EXPECT_EQ(until("attributes", R"({"watts":4})"), 0);
  server.set("switch.fan", "on");
  EXPECT_EQ(until("text", "on"), 1);
  EXPECT_EQ(text("value"), "true");
}

TEST_F(StateNodeFixture, ComingBackTheSameIsNoChange) {
  server.set("switch.fan", "on");
  connect();
  follow("switch.fan");
  until("text", "on");
  server.set("switch.fan", "unavailable");
  EXPECT_EQ(until("available", "false"), 0);
  EXPECT_EQ(text("value"), "true") << "the last that is known";
  server.set("switch.fan", "on");
  EXPECT_EQ(until("available", "true"), 0);
  server.dropClients();
  EXPECT_EQ(until("available", "false"), 0);
  EXPECT_EQ(until("available", "true"), 0);
  server.set("switch.fan", "unavailable");
  server.set("switch.fan", "off");
  EXPECT_EQ(until("text", "off"), 1);
}

TEST_F(StateNodeFixture, AButtonsFirstPressIsAChange) {
  server.set("event.bell", "unknown");
  server.set("event.gate", "unavailable");
  connect();
  follow("event.bell");
  EXPECT_EQ(until("text", "unknown"), 0);
  server.set("event.bell", "2026-12-24T08:00:00");
  EXPECT_EQ(until("text", "2026-12-24T08:00:00"), 1);
  // That one may have been pressed long ago.
  node.setEntity("event.gate");
  until("text", "unavailable");
  server.set("event.gate", "2026-12-01T08:00:00");
  EXPECT_EQ(until("text", "2026-12-01T08:00:00"), 0);
}

TEST_F(StateNodeFixture, FollowsAnAttribute) {
  server.set("media_player.tv", "idle", json(R"({"volume_level": 0.4})"));
  connect();
  follow("media_player.tv", "volume_level");
  EXPECT_EQ(until("value", "0.4"), 0);
  server.set("media_player.tv", "playing", json(R"({"volume_level": 0.4})"));
  EXPECT_EQ(until("text", "playing"), 0);
  server.set("media_player.tv", "playing", json(R"({"volume_level": 0.5})"));
  EXPECT_EQ(until("value", "0.5"), 1);
}

TEST_F(StateNodeFixture, GivesEachChangeItsStep) {
  server.set("sensor.n", "start");
  connect();
  follow("sensor.n");
  until("text", "start");
  for (const char *is : {"1", "2", "3"})
    server.set("sensor.n", is);
  std::this_thread::sleep_for(100ms);
  Texts all;
  for (int i = 0; i < 5; ++i) {
    node.process();
    if (pulsed(node, "changed", seen))
      all.push_back(text("value"));
  }
  EXPECT_EQ(all, (Texts{"1", "2", "3"}));
}

TEST_F(StateNodeFixture, SaysWhyThereIsNothing) {
  node.startNode();
  node.process();
  EXPECT_NE(text("error"), "");
  connect();
  follow("");
  node.process();
  EXPECT_EQ(text("error"), "Choose the entity to follow.");
  node.setEntity("switch.none");
  node.process();
  EXPECT_NE(text("error").find("no entity 'switch.none'"), std::string::npos);
  EXPECT_EQ(text("available"), "false");
  // It may come yet.
  server.set("switch.none", "on");
  until("text", "on");
  EXPECT_EQ(text("error"), "");
}

struct EventNodeFixture : HomeFixture {
  PhHomeAssistantEventNode node;
  uint64_t seen = 0;

  void follow(const std::string &event, const std::string &match = {}) {
    node.setHome(PhRef<PhHomeAssistantResource>(home));
    node.setEvent(event);
    node.setMatch(match);
    node.startNode();
    seen = node.findOutput("fired")->revision();
  }
  void TearDown() override {
    node.stopNode();
    node.setHome({});
    HomeFixture::TearDown();
  }
  std::string text(const char *output) {
    return phValueText(node.findOutput(output)->value());
  }
  // The type and data of all that fires until there are `count`, and a moment
  // for more.
  Texts fired(size_t count) {
    Texts all;
    const auto step = [&] {
      node.process();
      if (pulsed(node, "fired", seen))
        all.push_back(text("type") + " " + text("data"));
      return all.size() >= count;
    };
    eventually(step, count > 0 ? 5s : 0ms);
    for (int i = 0; i < 10; ++i) {
      std::this_thread::sleep_for(10ms);
      step();
    }
    return all;
  }
  void awaitListeners(const char *type, int count) {
    EXPECT_TRUE(eventually([&] { return server.listeners(type) == count; }))
        << server.listeners(type);
  }
};

TEST_F(EventNodeFixture, FiresForEachInOrder) {
  connect();
  follow(" tag_scanned ");
  awaitListeners("tag_scanned", 1);
  server.fire("other", json("{}"));
  for (const char *data :
       {R"({"tag_id":"a"})", R"({"tag_id":"a"})", R"({"tag_id":"b"})"})
    server.fire("tag_scanned", json(data));
  EXPECT_EQ(fired(3), (Texts{R"(tag_scanned {"tag_id":"a"})",
                             R"(tag_scanned {"tag_id":"a"})",
                             R"(tag_scanned {"tag_id":"b"})"}));
  EXPECT_EQ(text("error"), "");
  node.setMatch(R"({"tag_id": "b"})");
  server.fire("tag_scanned", json(R"({"tag_id":"a"})"));
  server.fire("tag_scanned", json(R"({"tag_id":"b","device_id":null})"));
  EXPECT_EQ(fired(1).size(), 1u);
  node.setMatch("tag_id = b");
  server.fire("tag_scanned", json(R"({"tag_id":"b"})"));
  EXPECT_EQ(fired(0), Texts{});
  EXPECT_NE(text("error").find("JSON"), std::string::npos);
}

TEST_F(EventNodeFixture, AnEntityStandsForItsEvents) {
  const auto rings = [&](const char *when, const char *how) {
    server.set("event.bell", when,
               PhArchive::object({{"event_type", PhArchive(how)}}));
  };
  rings("2026-12-24T08:00:00", "ring");
  server.isAdmin = false; // it takes none
  connect();
  follow("Event.Bell");
  EXPECT_EQ(fired(0), Texts{}) << "it rang before";
  // The same again is another.
  rings("2026-12-24T09:00:00", "ring");
  rings("2026-12-24T09:00:01", "ring");
  rings("2026-12-24T09:00:02", "double");
  EXPECT_EQ(fired(3), (Texts{R"(ring {"event_type":"ring"})",
                             R"(ring {"event_type":"ring"})",
                             R"(double {"event_type":"double"})"}));
  EXPECT_EQ(text("error"), "");
  // Out of reach and back, nothing happened.
  server.set("event.bell", "unavailable");
  rings("2026-12-24T09:00:02", "double");
  // Nor is it to ring late.
  server.dropClients();
  rings("2026-12-24T09:30:00", "ring");
  ASSERT_TRUE(eventually([&] {
    const auto bell = home->find("event.bell");
    return bell && bell->state == "2026-12-24T09:30:00";
  }));
  EXPECT_EQ(fired(0), Texts{});
  rings("2026-12-24T10:00:00", "ring");
  EXPECT_EQ(fired(1), Texts{R"(ring {"event_type":"ring"})"});
}

TEST_F(EventNodeFixture, IsAskedForWhileSomebodyListens) {
  connect();
  follow("tag_scanned");
  awaitListeners("tag_scanned", 1);
  auto other = home->listenToEvent("tag_scanned");
  server.fire("tag_scanned", json("{}"));
  EXPECT_EQ(fired(1).size(), 1u);
  EXPECT_EQ(other->take().size(), 1u);
  EXPECT_EQ(server.listeners("tag_scanned"), 1) << "once for all";
  // Again after the connection was lost.
  server.dropClients();
  awaitListeners("tag_scanned", 1);
  server.fire("tag_scanned", json("{}"));
  EXPECT_EQ(fired(1).size(), 1u);
  node.setEvent("zha_event");
  awaitListeners("zha_event", 1);
  EXPECT_EQ(server.listeners("tag_scanned"), 1) << "the other still does";
  other.reset();
  awaitListeners("tag_scanned", 0);
  node.stopNode();
  awaitListeners("zha_event", 0);
}

TEST_F(EventNodeFixture, SaysWhyThereIsNothing) {
  node.startNode();
  node.process();
  EXPECT_NE(text("error").find("No home"), std::string::npos);
  server.isAdmin = false;
  connect();
  follow("");
  node.process();
  EXPECT_EQ(text("error"), "Choose the event.");
  node.setEvent("event.none");
  node.process();
  EXPECT_NE(text("error").find("no entity"), std::string::npos);
  node.setEvent("tag_scanned");
  EXPECT_TRUE(eventually([&] {
    node.process();
    return text("error").find("administrator") != std::string::npos;
  })) << text("error");
  EXPECT_TRUE(isConnected());
}

TEST_F(EventNodeFixture, EventsAreOffered) {
  server.set("event.bell", "unknown",
             json(R"({"friendly_name": "Door bell"})"));
  server.set("switch.fan", "on");
  connect();
  node.setHome(PhRef<PhHomeAssistantResource>(home));
  const std::string options = node.eventOptions();
  EXPECT_TRUE(options.starts_with("event.bell\tDoor bell (event.bell)\n"))
      << options;
  EXPECT_NE(options.find("tag_scanned\t"), std::string::npos);
  EXPECT_EQ(options.find("switch.fan"), std::string::npos);
}

struct ActionNodeFixture : HomeFixture {
  PhHomeAssistantActionNode node;
  uint64_t done = 0;
  uint64_t failed = 0;

  void SetUp() override {
    HomeFixture::SetUp();
    node.setHome(PhRef<PhHomeAssistantResource>(home));
    node.startNode();
    node.process();
    done = node.findOutput("done")->revision();
    failed = node.findOutput("failed")->revision();
  }
  void TearDown() override {
    node.stopNode();
    node.setHome({});
    HomeFixture::TearDown();
  }
  void fire() {
    node.findInput("trigger")->receivePulse();
    node.process();
  }
  bool fires(const char *output, uint64_t &seen) {
    return eventually([&] {
      node.process();
      return pulsed(node, output, seen);
    });
  }
  std::string error() const {
    return node.findOutput("error")->value().toString();
  }
};

TEST_F(ActionNodeFixture, DoesWhatItSays) {
  connect();
  node.setAction("switch.turn_on");
  node.setEntity("switch.a, switch.b");
  node.setData(R"({"level": {{level}}})");
  node.findInput("level")->setValue(PhVariant(0.5));
  fire();
  ASSERT_TRUE(fires("done", done)) << error();
  node.findInput("entity")->setValue(PhVariant("switch.c"));
  node.findInput("data")->setValue(*phValueFromJson(R"({"own": 1})"));
  fire();
  ASSERT_TRUE(fires("done", done)) << error();
  const auto calls = server.calls();
  ASSERT_EQ(calls.size(), 2u);
  EXPECT_EQ(calls[0]["target"]["entity_id"],
            json(R"(["switch.a", "switch.b"])"));
  EXPECT_EQ(calls[0]["service_data"], json(R"({"level": 0.5})"));
  EXPECT_EQ(calls[1]["target"]["entity_id"], json(R"(["switch.c"])"));
  EXPECT_EQ(calls[1]["service_data"], json(R"({"own": 1})"));

  node.setAction("weather.get_forecasts");
  fire();
  ASSERT_TRUE(fires("done", done)) << error();
  EXPECT_EQ(phValueJson(node.findOutput("response")->value()),
            R"({"sunny":true})");
}

TEST_F(ActionNodeFixture, SaysWhatWentWrong) {
  node.setAction("switch.broken");
  fire();
  ASSERT_TRUE(fires("failed", failed));
  EXPECT_EQ(error(), "Not connected to Home Assistant.");
  connect();
  fire();
  ASSERT_TRUE(fires("failed", failed));
  EXPECT_EQ(error(), "The device is broken");
  node.setData("{");
  fire();
  ASSERT_TRUE(fires("failed", failed));
  EXPECT_EQ(error(), "The data is no JSON object.");
  EXPECT_EQ(server.calls().size(), 1u);
}

// What comes while one is under way is one more, with the last of the values.
TEST_F(ActionNodeFixture, DoesNotFloodADevice) {
  connect();
  node.setAction("media_player.volume_set");
  node.setData(R"({"volume_level": {{level}}})");
  server.setAnswers(false);
  node.setTimeout(1.0f);
  for (int i = 0; i <= 100; ++i) {
    node.findInput("level")->setValue(PhVariant(i));
    fire();
    if (i == 0)
      ASSERT_TRUE(eventually([&] { return server.calls().size() == 1; }));
  }
  server.setAnswers(true);
  ASSERT_TRUE(fires("done", done)) << error();
  const auto calls = server.calls();
  ASSERT_EQ(calls.size(), 2u);
  EXPECT_EQ(calls[1]["service_data"]["volume_level"].asInt(), 100);
}

TEST_F(ActionNodeFixture, StoppingDoesNotWaitForAnAnswer) {
  connect();
  server.setAnswers(false);
  node.setAction("script.long");
  fire();
  ASSERT_TRUE(eventually([&] { return server.calls().size() == 1; }));
  const auto start = Clock::now();
  node.stopNode();
  EXPECT_LT(Clock::now() - start, 1s);
}

// Against one that is running, which PH_TEST_HOME_ASSISTANT names
// ("http://192.168.1.10:8123"), with the token PH_TEST_HOME_ASSISTANT_TOKEN.
// It only looks, and asks for no action.
TEST(PhHomeAssistantReal, IsAsTheTestsOneIs) {
  const char *url = std::getenv("PH_TEST_HOME_ASSISTANT");
  const char *token = std::getenv("PH_TEST_HOME_ASSISTANT_TOKEN");
  if (!url || !token)
    GTEST_SKIP() << "PH_TEST_HOME_ASSISTANT names none";
  PhSettingsServer settings;
  settings.initialize();
  HomeFixture::secret(token);
  auto home = std::make_shared<PhHomeAssistantResource>();
  home->setUrl(url);
  home->setCredential("home");
  home->setTestPace(300ms, 10s);
  home->enable();
  ASSERT_TRUE(eventually(
      [&] {
        return home->isStreaming() && home->find("sun.sun") &&
               !home->actionOptions().empty();
      },
      20s))
      << home->status().message;
  const auto lines = [](const std::string &text) {
    return std::ranges::count(text, '\n');
  };
  std::cout << home->status().message << "\n"
            << lines(home->entityOptions()) << " entities, "
            << lines(home->actionOptions()) << " actions\n";
  EXPECT_FALSE(home->attributeOptions("sun.sun").empty());
  EXPECT_NE(home->actionOptions().find("homeassistant.toggle"),
            std::string::npos);
  // The sun moves every few minutes, in the quietest home. The other is an
  // administrator's.
  auto changes = home->listenToEvent("state_changed");
  auto tags = home->listenToEvent("tag_scanned");
  std::vector<PhHomeAssistantEvent> heard;
  EXPECT_TRUE(eventually(
      [&] {
        heard = changes->take();
        return !heard.empty();
      },
      5min))
      << home->eventError("state_changed");
  if (!heard.empty()) {
    EXPECT_EQ(heard.front().type, "state_changed");
    EXPECT_FALSE(heard.front().data.value("entity_id", "").empty());
  }
  std::cout << "heard of " << heard.size() << " change(s)\n"
            << "tag_scanned: " << home->eventError("tag_scanned") << "\n"
            << home->eventOptions();
  std::this_thread::sleep_for(2s); // asked whether it is there, and it is
  EXPECT_TRUE(home->isStreaming()) << home->status().message;
  home->disable();
  home.reset();
  settings.finalize();
}
