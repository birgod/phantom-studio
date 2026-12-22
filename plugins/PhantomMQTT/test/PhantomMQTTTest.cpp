#include <graph/PhGraphPort.hpp>
#include <graph/PhGraphValue.hpp>
#include <settings/PhCredentialSettings.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhFakeMqttBroker.hpp"
#include "PhMqttConnectionResource.hpp"
#include "PhMqttNodes.hpp"
#include "PhMqttPacket.hpp"
#include "PhTestCertificates.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

using namespace std::chrono_literals;
using namespace std::string_literals;

namespace {

using Clock = std::chrono::steady_clock;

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

// A packet as phMqtt... wrote it, taken apart: one of up to 127 bytes.
PhMqttPacket packetOf(const std::string &bytes) {
  return {static_cast<PhMqttPacketType>(static_cast<uint8_t>(bytes[0]) >> 4),
          static_cast<uint8_t>(bytes[0] & 15), bytes.substr(2)};
}

struct MqttFixture : ::testing::Test {
  PhSettingsServer settings;
  PhFakeMqttBroker broker;
  std::shared_ptr<PhMqttConnectionResource> connection =
      std::make_shared<PhMqttConnectionResource>();

  void SetUp() override {
    settings.initialize();
    connection->setHost("127.0.0.1");
    connection->setPort(broker.port());
  }
  void TearDown() override {
    while (connection->isEnabled())
      connection->disable();
    connection.reset();
    broker.stop();
    settings.finalize();
  }

  bool isConnected() const { return connection->isStreaming(); }
  std::string said() const { return connection->status().message; }
  void connect() {
    broker.start();
    connection->enable();
    ASSERT_TRUE(eventually([&] { return isConnected(); })) << said();
  }
  bool hasSubscribed(const std::string &filter) {
    return eventually([&] { return broker.subscriptions().contains(filter); });
  }

  // What `listener` has, once there are `count` and a moment for more.
  static std::vector<std::string> payloads(PhMqttListener &listener,
                                           size_t count) {
    std::vector<std::string> all;
    const auto take = [&] {
      for (const auto &m : listener.take())
        all.push_back(m->payload);
      return all.size() >= count;
    };
    eventually(take, count > 0 ? 5s : 0ms);
    std::this_thread::sleep_for(50ms);
    take();
    return all;
  }
};

using Texts = std::vector<std::string>;

int pulses(PhGraphNode &node, const char *name, uint64_t &seen) {
  const uint64_t revision = node.findOutput(name)->revision();
  const int fired = revision != seen;
  seen = revision;
  return fired;
}

} // namespace

// ── The packets ────────────────────────────────────────────────────────────

// Byte by byte, from the standard's text.
TEST(PhMqttPacket, AreWrittenAsTheStandardSays) {
  PhMqttConnect c;
  c.clientId = "ab";
  c.keepAlive = 10;
  EXPECT_EQ(phMqttConnect(c), "\x10\x0E\x00\x04MQTT\x04\x02\x00\x0A\x00\x02"
                              "ab"s);
  c.user = "u";
  c.password = "pw";
  c.cleanSession = false;
  c.will = PhMqttMessage{"w", "bye", 1, true};
  EXPECT_EQ(phMqttConnect(c), "\x10\x1D\x00\x04MQTT\x04\xEC\x00\x0A\x00\x02"
                              "ab\x00\x01w\x00\x03"
                              "bye\x00\x01u\x00\x02pw"s);
  EXPECT_EQ(phMqttPublish({"a/b", "hi", 0, false}), "\x30\x07\x00\x03"
                                                    "a/bhi"s);
  EXPECT_EQ(phMqttPublish({"a/b", "hi", 1, true}, 10, true), "\x3B\x09\x00\x03"
                                                             "a/b\x00\x0Ahi"s);
  EXPECT_EQ(phMqttPuback(0x1234), "\x40\x02\x12\x34"s);
  EXPECT_EQ(phMqttSubscribe(10, {{"a/b", 1}, {"c", 0}}),
            "\x82\x0C\x00\x0A\x00\x03"
            "a/b\x01\x00\x01"
            "c\x00"s);
  EXPECT_EQ(phMqttUnsubscribe(10, {"a/b"}), "\xA2\x07\x00\x0A\x00\x03"
                                            "a/b"s);
  EXPECT_EQ(phMqttEmpty(PhMqttPacketType::Pingreq), "\xC0\x00"s);
  EXPECT_EQ(phMqttEmpty(PhMqttPacketType::Disconnect), "\xE0\x00"s);
}

TEST(PhMqttPacket, LengthsTakeAsManyBytesAsTheyNeed) {
  const auto header = [](size_t body) {
    return phMqttPublish({"t", std::string(body - 3, 'x')})
        .substr(1, body < 128     ? 1
                   : body < 16384 ? 2
                                  : 3);
  };
  EXPECT_EQ(header(127), "\x7F"s);
  EXPECT_EQ(header(128), "\x80\x01"s);
  EXPECT_EQ(header(16383), "\xFF\x7F"s);
  EXPECT_EQ(header(16384), "\x80\x80\x01"s);
}

TEST(PhMqttPacket, AMessageIsReadBack) {
  for (const PhMqttMessage &m :
       {PhMqttMessage{"a/b", "\x00\xFF"s, 1, true}, PhMqttMessage{"a", ""}}) {
    const auto read = phMqttReadPublish(packetOf(phMqttPublish(m, 77)));
    ASSERT_TRUE(read);
    EXPECT_EQ(read->message, m);
    EXPECT_EQ(read->id, m.qos ? 77 : 0);
  }
  for (const std::string &bad : {""s, "\x00"s,
                                 "\x00\x09"s
                                 "a",
                                 "\x00\x01"s
                                 "a"})
    EXPECT_FALSE(phMqttReadPublish({PhMqttPacketType::Publish, 2, bad}));
  EXPECT_FALSE(phMqttReadPublish({PhMqttPacketType::Publish, 4,
                                  "\x00\x01"s
                                  "a\x01\x01"}))
      << "QoS 2";
}

TEST(PhMqttPacket, WildcardsTakeWhatTheyStandFor) {
  const auto takes = [](const char *wide, const char *narrow) {
    return phMqttCovers(wide, narrow);
  };
  for (const auto &[wide, narrow] :
       std::vector<std::pair<const char *, const char *>>{
           {"a/b", "a/b"},
           {"#", "a/b"},
           {"a/#", "a"},
           {"a/#", "a/b/c"},
           {"a/+/c", "a/b/c"},
           {"a/+", "a/"},
           {"+/+", "/b"},
           {"$SYS/#", "$SYS/load"},
           {"a/#", "a/+/b"},
           {"a/#", "a/#"},
           {"a/+", "a/+"},
           {"#", "+/a"}})
    EXPECT_TRUE(takes(wide, narrow)) << wide << " " << narrow;
  for (const auto &[wide, narrow] :
       std::vector<std::pair<const char *, const char *>>{
           {"a/b", "a/B"},
           {"a/b", "a/b/c"},
           {"a/b/c", "a/b"},
           {"a/+", "a"},
           {"a/+", "a/b/c"},
           {"+", "/b"},
           {"#", "$SYS/load"},
           {"+/load", "$SYS/load"},
           {"a/+", "a/#"},
           {"a/b", "a/+"},
           {"a/#", "#"}})
    EXPECT_FALSE(takes(wide, narrow)) << wide << " " << narrow;
}

TEST(PhMqttPacket, WhatIsNoTopicIsSaid) {
  EXPECT_EQ(phMqttTopicError("home/hall 1/明かり"), "");
  EXPECT_NE(phMqttTopicError(""), "");
  EXPECT_NE(phMqttTopicError("a/+"), "");
  EXPECT_NE(phMqttTopicError("a\xFF"), "");
  EXPECT_NE(phMqttTopicError(std::string(65536, 'a')), "");
  for (const char *good : {"#", "+", "a/+/b", "a/#", "/"})
    EXPECT_EQ(phMqttFilterError(good), "") << good;
  for (const char *bad : {"", "a#", "a/#/b", "a+/b", "$share/g/a"})
    EXPECT_NE(phMqttFilterError(bad), "") << bad;
}

// ── The connection ─────────────────────────────────────────────────────────

TEST_F(MqttFixture, WhatIsPublishedComesToWhoListens) {
  connect();
  auto hall = connection->listen("home/hall/#", 1);
  auto lights = connection->listen("home/+/light", 0);
  ASSERT_TRUE(hasSubscribed("home/hall/#"));
  ASSERT_TRUE(hasSubscribed("home/+/light"));
  EXPECT_TRUE(connection->publish("home/hall/heat", "21.5", 1, false));
  EXPECT_TRUE(connection->publish("home/attic/light", "on", 0, false));
  EXPECT_TRUE(connection->publish("other", "x", 0, false));
  EXPECT_EQ(payloads(*hall, 1), Texts{"21.5"});
  EXPECT_EQ(payloads(*lights, 1), Texts{"on"});
  EXPECT_FALSE(connection->publish("home/+", "x", 0, false));
  // Gone with its listener.
  lights.reset();
  EXPECT_TRUE(eventually([&] { return broker.subscriptions().size() == 1; }));
}

// A message comes once to each, though this broker sends one for each
// subscription that takes it.
TEST_F(MqttFixture, ASubscriptionWithinAnotherIsNotASecondOne) {
  connect();
  auto all = connection->listen("home/#", 0);
  auto one = connection->listen("home/hall/light", 1);
  auto same = connection->listen("home/hall/light", 0);
  ASSERT_TRUE(eventually([&] {
    return broker.subscriptions() == std::map<std::string, int>{{"home/#", 1}};
  }));
  broker.publish({"home/hall/light", "on", 1});
  for (auto *listener : {all.get(), one.get(), same.get()})
    EXPECT_EQ(payloads(*listener, 1), Texts{"on"});
  // The wide one goes: what it stood for is subscribed to now.
  all.reset();
  ASSERT_TRUE(eventually([&] {
    return broker.subscriptions() ==
           std::map<std::string, int>{{"home/hall/light", 1}};
  }));
  broker.publish({"home/hall/light", "off", 0});
  EXPECT_EQ(payloads(*one, 1), Texts{"off"});
}

TEST_F(MqttFixture, WhoComesLaterIsToldWhatWasRetained) {
  connect();
  broker.publish({"state", "1", 0, true});
  auto first = connection->listen("#", 0);
  EXPECT_EQ(payloads(*first, 1), Texts{"1"});
  auto second = connection->listen("state", 0);
  auto taken = std::vector<std::shared_ptr<const PhMqttMessage>>();
  ASSERT_TRUE(eventually([&] { return !(taken = second->take()).empty(); }));
  EXPECT_TRUE(taken.front()->retain);
  EXPECT_EQ(payloads(*first, 0), Texts{}) << "it was told already";
  broker.publish({"state", "2", 0, true});
  EXPECT_EQ(payloads(*first, 1), Texts{"2"});
}

TEST_F(MqttFixture, ALostConnectionIsMadeAgain) {
  connect();
  auto listener = connection->listen("a", 0);
  ASSERT_TRUE(hasSubscribed("a"));
  broker.dropClients();
  ASSERT_TRUE(eventually([&] { return !isConnected(); }));
  EXPECT_EQ(connection->send({"b", "x", 0}), "Not connected to the broker.");
  ASSERT_TRUE(eventually([&] { return isConnected(); })) << said();
  ASSERT_TRUE(hasSubscribed("a"));
  broker.publish({"a", "again", 0});
  EXPECT_EQ(payloads(*listener, 1), Texts{"again"});
}

TEST_F(MqttFixture, AtLeastOnceSurvivesALostConnection) {
  connection->enable(); // the broker is not there yet
  EXPECT_EQ(connection->send({"a", "early", 1}), "");
  broker.setAcknowledges(false);
  broker.start();
  ASSERT_TRUE(eventually([&] { return !broker.publishedTo("a").empty(); }));
  broker.setAcknowledges(true);
  broker.dropClients();
  // It was not acknowledged, so it is sent again; and then no more.
  ASSERT_TRUE(eventually([&] { return broker.publishedTo("a").size() == 2; }));
  broker.dropClients();
  ASSERT_TRUE(eventually([&] { return broker.logins() == 3; }));
  EXPECT_EQ(connection->send({"b", "x", 1}), "");
  ASSERT_TRUE(eventually([&] { return !broker.publishedTo("b").empty(); }));
  EXPECT_EQ(broker.publishedTo("a").size(), 2u);
}

// It would be sent again for ever, and nothing else would come through.
TEST_F(MqttFixture, AMessageTheBrokerNeverTakesIsGivenUp) {
  broker.largest = 100;
  connect();
  EXPECT_EQ(connection->send({"a", "before", 1}), "");
  ASSERT_TRUE(eventually([&] { return !broker.publishedTo("a").empty(); }));
  EXPECT_EQ(connection->send({"a", std::string(1000, 'x'), 1}), "");
  EXPECT_EQ(connection->send({"a", "after", 1}), "");
  ASSERT_TRUE(eventually(
      [&] { return broker.publishedTo("a").back().payload == "after"; }, 40s))
      << said();
  EXPECT_EQ(broker.publishedTo("a").size(), 2u);
  ASSERT_TRUE(eventually([&] { return isConnected(); }));
}

TEST_F(MqttFixture, ManyMessagesKeepTheirOrder) {
  connect();
  auto listener = connection->listen("n", 1);
  ASSERT_TRUE(hasSubscribed("n"));
  Texts expected;
  for (int i = 0; i < 800; ++i) {
    expected.push_back(std::to_string(i));
    EXPECT_EQ(connection->send({"n", expected.back(), 1}), "");
  }
  EXPECT_EQ(payloads(*listener, expected.size()), expected);
}

TEST_F(MqttFixture, ABrokerThatFallsSilentIsLeft) {
  connection->setKeepAlive(5); // the least
  connect();
  // Asked after three quarters of it, and answering, it is kept.
  ASSERT_TRUE(eventually([&] { return broker.pings() >= 1; }, 8s));
  EXPECT_TRUE(isConnected());
  broker.setSilent(true);
  ASSERT_TRUE(eventually([&] { return !isConnected(); }, 20s));
  EXPECT_NE(said().find("no longer answers"), std::string::npos) << said();
}

TEST_F(MqttFixture, OthersAreToldWhetherItIsThere) {
  connection->setWillTopic("studio/status");
  connect();
  const auto last = [&] {
    const auto all = broker.publishedTo("studio/status");
    return all.empty() ? PhMqttMessage{} : all.back();
  };
  EXPECT_TRUE(eventually([&] { return last().payload == "online"; }));
  EXPECT_TRUE(last().retain);
  broker.dropClients();
  EXPECT_TRUE(eventually([&] {
    const auto all = broker.publishedTo("studio/status");
    return all.size() == 3 && all[1].payload == "offline" &&
           all[2].payload == "online";
  }));
  connection->disable();
  EXPECT_TRUE(eventually([&] { return last().payload == "offline"; }));
}

TEST_F(MqttFixture, WhatIsQueuedIsSentBeforeItLeaves) {
  connect();
  for (int i = 0; i < 50; ++i)
    EXPECT_EQ(connection->send({"last", std::to_string(i), i % 2}), "");
  connection->disable();
  EXPECT_TRUE(
      eventually([&] { return broker.publishedTo("last").size() == 50; }));
}

// Stopping does not wait for what does not answer: neither one that is being
// connected to, nor one that no longer reads.
TEST_F(MqttFixture, ASilentBrokerDoesNotHoldAStop) {
  broker.setSilent(true);
  broker.start();
  connection->enable();
  ASSERT_TRUE(eventually([&] { return broker.logins() == 1; }));
  const auto start = Clock::now();
  connection->disable();
  EXPECT_LT(Clock::now() - start, 2s);
}

TEST_F(MqttFixture, ARefusedLoginIsNotTriedOnAndOn) {
  broker.user = "stage";
  broker.password = "secret";
  auto &secrets = PhSettingsServer::section<PhCredentialSettings>()->secrets;
  broker.start();
  connection->setUser("stage");
  connection->setCredential("mqtt");
  connection->enable();
  ASSERT_TRUE(eventually(
      [&] { return connection->status().severity == PhSeverity::Error; }));
  EXPECT_EQ(broker.logins(), 0) << "there is no such secret: " << said();

  secrets["mqtt"] = "wrong";
  connection->reconnect();
  ASSERT_TRUE(eventually([&] {
    return said().find("refuses the login") != std::string::npos;
  })) << said();
  std::this_thread::sleep_for(1500ms);
  EXPECT_EQ(broker.logins(), 1);
  EXPECT_EQ(connection->status().actions, Texts{"reconnect"});

  secrets["mqtt"] = "secret";
  connection->reconnect();
  EXPECT_TRUE(eventually([&] { return isConnected(); })) << said();
}

TEST_F(MqttFixture, ARefusedTopicIsSaid) {
  broker.refusedFilters = {"secret/#"};
  connect();
  auto listener = connection->listen("secret/#", 0);
  EXPECT_TRUE(
      eventually([&] { return !connection->filterError("secret/a").empty(); }));
  EXPECT_EQ(connection->filterError("a"), "");
  EXPECT_NE(connection->filterError("a/#/b"), "");
  EXPECT_EQ(connection->status().severity, PhSeverity::Warning);
  EXPECT_TRUE(isConnected());
}

TEST_F(MqttFixture, TlsTrustsTheAuthorityItIsGiven) {
  namespace fs = std::filesystem;
  const fs::path dir =
      fs::temp_directory_path() /
      ("ph-mqtt-" + std::to_string(Clock::now().time_since_epoch().count()));
  fs::create_directories(dir);
  const auto write = [&](const char *name, const char *text) {
    std::ofstream(dir / name, std::ios::binary) << text;
    return (dir / name).string();
  };
  broker.certFile = write("cert.pem", kCertificate);
  broker.keyFile = write("key.pem", kPrivateKey);
  broker.start();
  connection->setTls(true);
  connection->setCaFile(write("other.pem", kOtherCertificate));
  connection->enable();
  ASSERT_TRUE(eventually([&] {
    return said().find("not trusted") != std::string::npos;
  })) << said();
  EXPECT_EQ(broker.logins(), 0);
  connection->setCaFile(broker.certFile);
  ASSERT_TRUE(eventually([&] { return isConnected(); })) << said();
  auto listener = connection->listen("a", 0);
  ASSERT_TRUE(hasSubscribed("a"));
  const std::string large(300'000, 'x');
  EXPECT_TRUE(connection->publish("a", large, 1, false));
  EXPECT_EQ(payloads(*listener, 1), Texts{large});
  connection->disable();
  fs::remove_all(dir);
}

TEST_F(MqttFixture, ItSaysWhatItNeeds) {
  connection->setHost("");
  connection->enable();
  EXPECT_TRUE(eventually([&] { return said() == "Give the broker's host."; }));
  connection->setHost("127.0.0.1");
  connection->setKeepSession(true);
  EXPECT_TRUE(
      eventually([&] { return said().find("clientId") != std::string::npos; }));
  EXPECT_EQ(connection->status().severity, PhSeverity::Info);
}

// Against a broker that is running, which PH_TEST_MQTT_BROKER names
// ("127.0.0.1:1883"), and PH_TEST_MQTT_CA (a PEM file) for one with TLS.
// Skipped otherwise.
TEST(PhMqttRealBroker, DoesWhatTheTestsBrokerDoes) {
  const char *where = std::getenv("PH_TEST_MQTT_BROKER");
  if (!where)
    GTEST_SKIP() << "PH_TEST_MQTT_BROKER names no broker";
  const std::string address = where;
  const size_t colon = address.rfind(':');
  ASSERT_NE(colon, std::string::npos);
  const std::string own =
      "ph" + std::to_string(Clock::now().time_since_epoch().count() % 1000000);
  const std::string root = "phantom-test/" + own + "/";
  const auto make = [&](const std::string &id) {
    auto connection = std::make_shared<PhMqttConnectionResource>();
    connection->setHost(address.substr(0, colon));
    connection->setPort(std::stoi(address.substr(colon + 1)));
    if (const char *ca = std::getenv("PH_TEST_MQTT_CA")) {
      connection->setTls(true);
      connection->setCaFile(ca);
    }
    connection->setClientId(id);
    return connection;
  };
  const auto connect = [](PhMqttConnectionResource &connection) {
    connection.enable();
    return eventually([&] { return connection.isStreaming(); });
  };
  using Pairs = std::vector<std::pair<std::string, bool>>;
  const auto take = [](PhMqttListener &listener, size_t count) {
    Pairs all;
    const auto more = [&] {
      for (const auto &m : listener.take())
        all.emplace_back(m->payload, m->retain);
      return all.size() >= count;
    };
    eventually(more);
    std::this_thread::sleep_for(200ms);
    more();
    return all;
  };

  const auto a = make(own + "a");
  a->setKeepSession(true);
  a->setWillTopic(root + "a");
  const auto b = make(own + "b");
  ASSERT_TRUE(connect(*a)) << a->status().message;
  ASSERT_TRUE(connect(*b)) << b->status().message;

  // The state of the other, wildcards, and overlapping subscriptions.
  auto everything = b->listen(root + "#", 1);
  EXPECT_EQ(take(*everything, 1), (Pairs{{"online", true}}));
  auto one = b->listen(root + "+/heat", 0);
  auto status = b->listen(root + "a", 0);
  EXPECT_EQ(take(*status, 1), (Pairs{{"online", true}}));
  const std::string large(1'500'000, 'x');
  EXPECT_EQ(a->send({root + "hall/heat", large, 1}), "");
  EXPECT_EQ(a->send({root + "hall/heat", "2", 0}), "");
  EXPECT_EQ(take(*everything, 2), (Pairs{{large, false}, {"2", false}}));
  EXPECT_EQ(take(*one, 2), (Pairs{{large, false}, {"2", false}}));

  // Many, in order.
  Pairs expected;
  auto mine = a->listen(root + "to-a", 1);
  std::this_thread::sleep_for(200ms); // for the broker to know
  EXPECT_EQ(b->send({root + "to-a", "first", 1}), "");
  ASSERT_EQ(take(*mine, 1), (Pairs{{"first", false}}));
  for (int i = 0; i < 900; ++i) {
    expected.emplace_back(std::to_string(i), false);
    EXPECT_EQ(b->send({root + "to-a", expected.back().first, 1}), "");
  }
  EXPECT_EQ(take(*mine, expected.size()), expected);
  take(*everything, expected.size() + 1);

  // While it is away its messages are kept, and others are told.
  a->disable();
  EXPECT_EQ(take(*status, 1), (Pairs{{"offline", false}}));
  EXPECT_EQ(b->send({root + "to-a", "missed", 1}), "");
  std::this_thread::sleep_for(200ms);
  ASSERT_TRUE(connect(*a)) << a->status().message;
  EXPECT_EQ(take(*mine, 1), (Pairs{{"missed", false}}));

  // What was retained goes with an empty message.
  a->disable();
  a->setWillTopic("");
  a->setKeepSession(false); // and the session, as it connects
  ASSERT_TRUE(connect(*a)) << a->status().message;
  EXPECT_EQ(b->send({root + "a", "", 1, true}), "");
  std::this_thread::sleep_for(200ms);
  auto late = b->listen(root + "a", 0);
  EXPECT_EQ(take(*late, 0), Pairs{});
  a->disable();
  b->disable();
}

// ── The nodes ──────────────────────────────────────────────────────────────

TEST_F(MqttFixture, TheSubscribeNodeGivesEachMessageItsStep) {
  connect();
  PhMqttSubscribeNode node;
  node.setConnection(PhRef<PhMqttConnectionResource>(connection));
  node.startNode();
  node.process();
  EXPECT_EQ(node.findOutput("error")->value().toString(),
            "Give the topic to listen to.");
  node.setTopic("room/+"); // while it runs
  ASSERT_TRUE(hasSubscribed("room/+"));
  broker.publish({"room/1", R"({"t": 21.5})"});
  broker.publish({"room/2", "plain"});
  uint64_t seen = node.findOutput("received")->revision();
  const auto step = [&] {
    return eventually([&] {
      node.process();
      return pulses(node, "received", seen) == 1;
    });
  };
  ASSERT_TRUE(step());
  EXPECT_EQ(node.findOutput("topic")->value().toString(), "room/1");
  EXPECT_DOUBLE_EQ(phValueAt(node.findOutput("data")->value(), "t")->toReal(),
                   21.5);
  EXPECT_EQ(node.findOutput("error")->value().toString(), "");
  ASSERT_TRUE(step());
  EXPECT_EQ(node.findOutput("data")->value().toString(), "plain");
  node.process();
  EXPECT_FALSE(pulses(node, "received", seen));

  // Bytes come as they are.
  broker.publish({"room/3", "\x00\xFF\x01"s});
  ASSERT_TRUE(step());
  EXPECT_EQ(node.findOutput("text")->value().toString(), "\x00\xFF\x01"s);

  node.setLatest(true);
  for (int i = 0; i < 5; ++i)
    broker.publish({"room/1", std::to_string(i)});
  std::this_thread::sleep_for(200ms);
  ASSERT_TRUE(step());
  EXPECT_EQ(node.findOutput("text")->value().toString(), "4");
  EXPECT_EQ(node.findOutput("waiting")->value().toInteger(), 0);
  node.stopNode();
  EXPECT_TRUE(eventually([&] { return broker.subscriptions().empty(); }));
}

TEST_F(MqttFixture, ThePublishNodeTellsChangesAndWhatItIsAsked) {
  PhMqttPublishNode node;
  node.setConnection(PhRef<PhMqttConnectionResource>(connection));
  node.setTopic("level");
  node.setOnChange(true);
  node.startNode();
  uint64_t done = node.findOutput("done")->revision();
  uint64_t failed = node.findOutput("failed")->revision();
  const auto step = [&](const PhVariant &payload) {
    node.findInput("payload")->setValue(payload);
    node.process();
  };
  step(PhVariant()); // nothing there yet
  step(PhVariant(1));
  EXPECT_FALSE(pulses(node, "done", done));
  EXPECT_FALSE(pulses(node, "failed", failed));
  EXPECT_NE(node.findOutput("error")->value().toString(), "");
  node.findInput("publish")->receivePulse();
  step(PhVariant(1));
  EXPECT_TRUE(pulses(node, "failed", failed));

  connect(); // the change it could not tell is told now
  step(PhVariant(1));
  EXPECT_TRUE(pulses(node, "done", done));
  EXPECT_EQ(node.findOutput("error")->value().toString(), "");
  step(PhVariant(1));
  EXPECT_FALSE(pulses(node, "done", done));
  step(*phValueFromJson(R"({"a":[1,2]})"));
  node.findInput("topic")->setValue(PhVariant("other"));
  node.setOnChange(false);
  step(PhVariant("quiet"));
  node.findInput("publish")->receivePulse();
  node.setRetain(true);
  step(PhVariant("asked"));
  ASSERT_TRUE(eventually([&] { return broker.published().size() >= 3; }));
  EXPECT_EQ(broker.published(),
            (std::vector<PhMqttMessage>{{"level", "1", 0, false},
                                        {"level", R"({"a":[1,2]})", 0, false},
                                        {"other", "asked", 0, true}}));
  node.stopNode();
}
