#include <device/actuator/PhActuator.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphPort.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhTcpListener.hpp>
#include <network/PhTcpSocket.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhPjLink.hpp"
#include "PhPjLinkNode.hpp"
#include "PhPjLinkResource.hpp"

#include <algorithm>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// No projector is needed: a fake one answers as the Specifications say.
namespace {

using namespace std::chrono_literals;

// The numbers of the Specifications' own example.
constexpr const char *kPassword = "JBMIAProjectorLink";
constexpr const char *kRandom = "498e4a67";
constexpr const char *kLongRandom = "3db25e10f69c47a85adb24cf361897e0";

bool eventually(const std::function<bool()> &is,
                std::chrono::milliseconds timeout = 5s) {
  const auto end = std::chrono::steady_clock::now() + timeout;
  while (!is()) {
    if (std::chrono::steady_clock::now() > end)
      return false;
    std::this_thread::sleep_for(2ms);
  }
  return true;
}

class FakeProjector {
public:
  enum class Lock { None, Md5, Sha256 };

  FakeProjector() {
    _listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
    port = _listener.localEndpoint().port();
    _thread = std::jthread([this](std::stop_token stop) {
      while (!stop.stop_requested())
        if (auto socket = _listener.accept(); socket && !stop.stop_requested())
          serve(*socket, stop);
    });
  }
  ~FakeProjector() {
    _thread.request_stop();
    _listener.wake();
    _thread.join();
  }

  void set(const std::string &name, const std::string &value) {
    std::lock_guard lock(_mutex);
    _values[name] = value;
  }
  std::string get(const std::string &name) const {
    std::lock_guard lock(_mutex);
    const auto it = _values.find(name);
    return it != _values.end() ? it->second : "";
  }
  void lock(Lock kind) {
    std::lock_guard lock(_mutex);
    _lock = kind;
  }
  // What it was told, not what it was asked.
  std::vector<std::string> told() const {
    std::lock_guard lock(_mutex);
    return _told;
  }
  size_t asked(const std::string &command) const {
    std::lock_guard lock(_mutex);
    return static_cast<size_t>(std::ranges::count(_asked, command));
  }
  int sessions() const {
    std::lock_guard lock(_mutex);
    return _sessions;
  }

  uint16_t port = 0;

private:
  static bool say(PhTcpSocket &socket, const std::string &line) {
    const std::string bytes = line + "\r";
    return socket.sendAll(bytes.data(), bytes.size());
  }

  void serve(PhTcpSocket &socket, const std::stop_token &stop) {
    Lock kind;
    {
      std::lock_guard lock(_mutex);
      kind = _lock;
      ++_sessions;
    }
    say(socket,
        kind == Lock::None ? "PJLINK 0" : "PJLINK 1 " + std::string(kRandom));
    bool isIn = kind == Lock::None;
    std::string received;
    while (!stop.stop_requested()) {
      if (!socket.waitReadable(20ms))
        continue;
      char chunk[256];
      const long size = socket.receive(chunk, sizeof(chunk));
      if (size <= 0)
        return;
      received.append(chunk, static_cast<size_t>(size));
      for (size_t end; (end = received.find('\r')) != std::string::npos;) {
        std::string line = received.substr(0, end);
        received.erase(0, end + 1);
        if (!isIn) {
          if (line == "PJLINK 2") {
            if (kind != Lock::Sha256)
              return; // an old one hangs up on it
            say(socket, "PJLINK 2 " + std::string(kLongRandom));
            continue;
          }
          std::string digest;
          if (kind == Lock::Md5)
            digest = PhPjLink::digestMd5(kRandom, kPassword);
          else if (line.size() > 32)
            digest = PhPjLink::digestSha256(kLongRandom, line.substr(0, 32),
                                            kPassword);
          if (digest.empty() || !line.starts_with(digest)) {
            say(socket, "PJLINK ERRA");
            continue;
          }
          isIn = true;
          line = line.substr(digest.size());
        }
        if (const std::string answer = handle(line); !answer.empty())
          say(socket, line.substr(0, 6) + "=" + answer);
      }
    }
  }

  std::string handle(const std::string &line) {
    std::lock_guard lock(_mutex);
    const std::string name = line.substr(2, 4);
    const std::string value = line.substr(7);
    if (value[0] == '?') {
      _asked.push_back(line);
      // In standby it says no more than who it is.
      if (_values["POWR"] != "1" &&
          (name.starts_with("IN") || name == "AVMT" || name == "FREZ") &&
          !name.starts_with("INF"))
        return "ERR3";
      const auto it = _values.find(name + value.substr(1));
      return it != _values.end() ? it->second : "ERR1";
    }
    _told.push_back(line);
    if (name != "POWR" && _values["POWR"] != "1")
      return "ERR3";
    if (name == "INPT" &&
        (" " + _values["INST"]).find(" " + value) == std::string::npos)
      return "ERR2";
    if (name == "AVMT")
      _values[name] = value[1] == '1' ? value : "30";
    else if (name == "POWR" && _values.contains("slowly"))
      _values[name] = value == "1" ? "3" : "2";
    else if (name != "SVOL")
      _values[name] = value;
    return "OK";
  }

  PhTcpListener _listener;
  mutable std::mutex _mutex;
  Lock _lock = Lock::None;
  std::map<std::string, std::string> _values = {
      {"CLSS", "2"},          {"POWR", "1"},
      {"NAME", "Stage left"}, {"INF1", "Maker"},
      {"INF2", "P100"},       {"INST", "11 31 32"},
      {"INNM11", "PC"},       {"INNM31", "HDMI 1"},
      {"INNM32", "HDMI 2"},   {"INPT", "31"},
      {"AVMT", "30"},         {"FREZ", "0"},
      {"ERST", "000000"},     {"LAMP", "120 1 4500 0"},
  };
  std::vector<std::string> _told;
  std::vector<std::string> _asked;
  int _sessions = 0;
  std::jthread _thread;
};

class PhPjLinkTest : public testing::Test {
protected:
  void SetUp() override {
    projector->setHost("127.0.0.1");
    projector->setPort(fake.port);
    projector->setTestPace(30ms);
  }
  void TearDown() override {
    while (projector->isEnabled())
      projector->disable();
  }
  bool isHeard() const {
    return eventually([&] { return projector->state().isOnline; });
  }
  bool says(const std::string &text) const {
    return eventually([&] {
      return projector->status().message.find(text) != std::string::npos;
    });
  }
  size_t timesTold(const std::string &line) const {
    const auto told = fake.told();
    return static_cast<size_t>(std::ranges::count(told, line));
  }

  FakeProjector fake;
  std::shared_ptr<PhPjLinkResource> projector =
      std::make_shared<PhPjLinkResource>();
};

} // namespace

TEST(PhPjLinkText, IsWrittenAndRead) {
  EXPECT_EQ(PhPjLink::command(1, "POWR", "1"), "%1POWR 1");
  const auto answer = PhPjLink::answer("%2innm=HDMI = 1");
  ASSERT_TRUE(answer);
  EXPECT_EQ(answer->name, "INNM");
  EXPECT_EQ(answer->value, "HDMI = 1");
  EXPECT_EQ(answer->error(), 0);
  EXPECT_EQ(PhPjLink::answer("%1NAME=")->value, "");
  EXPECT_EQ(PhPjLink::answer("%1POWR=ERR3")->error(), 3);
  EXPECT_FALSE(PhPjLink::answer("%1POWR"));
  EXPECT_FALSE(PhPjLink::answer("PJLINK 0"));

  using Kind = PhPjLink::Greeting::Kind;
  EXPECT_EQ(PhPjLink::greeting("PJLINK 0")->kind, Kind::Open);
  EXPECT_EQ(PhPjLink::greeting("PJLINK ERRA")->kind, Kind::Refused);
  const auto locked = PhPjLink::greeting("PJLINK 1 498e4a67");
  ASSERT_TRUE(locked);
  EXPECT_EQ(locked->kind, Kind::Password);
  EXPECT_EQ(locked->random, kRandom);
  EXPECT_FALSE(PhPjLink::greeting("PJLINK 1 498e"));
  EXPECT_FALSE(PhPjLink::greeting("HTTP/1.1 400 Bad Request"));
}

TEST(PhPjLinkText, ThePasswordIsNeverSaid) {
  EXPECT_EQ(PhPjLink::md5(""), "d41d8cd98f00b204e9800998ecf8427e");
  EXPECT_EQ(PhPjLink::md5(std::string(64, 'a')),
            "014842d480b571495a4a0363793f7367");
  EXPECT_EQ(PhPjLink::digestMd5(kRandom, kPassword),
            "5d8409bc1c3fa39749434aa3a5c38682");
  // The example of the Specifications, 5.1.
  EXPECT_EQ(PhPjLink::digestSha256(
                kLongRandom, "c14b279e603d8a5f17e849ba360f2dc5", kPassword),
            "c14b279e603d8a5f17e849ba360f2dc5"
            "70ab129eac6924d4c129c9c4fcf45be42e1e776325a66db67e5b6eee50f2a692");
}

TEST(PhPjLinkText, InputsHaveNames) {
  EXPECT_EQ(PhPjLink::inputName("31"), "Digital 1");
  EXPECT_EQ(PhPjLink::inputName("6Z"), "Internal Z");
  EXPECT_EQ(PhPjLink::inputName("71"), "");
  PhPjLinkState state;
  state.inputs = {{"11", ""}, {"31", "HDMI"}, {"32", "HDMI"}, {"51", "LAN"}};
  EXPECT_EQ(state.labelOf("11"), "RGB 1");
  EXPECT_EQ(state.labelOf("32"), "HDMI (32)");
  EXPECT_EQ(state.codeOf("hdmi (32)"), "32");
  EXPECT_EQ(state.codeOf("lan"), "51");
  EXPECT_EQ(state.codeOf("Digital 2"), "32");
  EXPECT_EQ(state.codeOf("1a"), "1A");
  EXPECT_EQ(state.codeOf("Scart"), "");

  bool isError = false;
  state.complaints = "010020";
  EXPECT_EQ(state.complaint(&isError), "Lamp warning, filter error");
  EXPECT_TRUE(isError);
  state.complaints = "000000";
  EXPECT_EQ(state.complaint(&isError), "");
  EXPECT_FALSE(isError);
}

TEST_F(PhPjLinkTest, SaysHowItIs) {
  projector->enable();
  ASSERT_TRUE(isHeard()) << projector->status().message;
  EXPECT_EQ(projector->power(), PhPjLinkPower::On);
  EXPECT_EQ(projector->input(), "HDMI 1");
  EXPECT_EQ(projector->inputOptions(), "PC\nHDMI 1\nHDMI 2");
  EXPECT_EQ(projector->projectorName(), "Stage left Maker P100");
  EXPECT_EQ(projector->lampHours(), 4500);
  EXPECT_TRUE(says("On, HDMI 1."));
  EXPECT_EQ(projector->status().severity, PhSeverity::Ok);
  EXPECT_EQ(projector->actuatorFeedback("Power"), 1.0f);

  // What does not change is asked once, what does every time; and each time on
  // a connection of its own.
  EXPECT_TRUE(eventually([&] { return fake.sessions() >= 4; }));
  EXPECT_EQ(fake.asked("%1NAME ?"), 1u);
  EXPECT_GE(fake.asked("%1POWR ?"), 3u);

  fake.set("ERST", "010000");
  EXPECT_TRUE(says("Lamp warning"));
  EXPECT_EQ(projector->status().severity, PhSeverity::Warning);
  fake.set("ERST", "000200");
  EXPECT_TRUE(says("Cover error"));
  EXPECT_EQ(projector->status().severity, PhSeverity::Error);
}

TEST_F(PhPjLinkTest, AnOldOneIsSpokenToAsItKnows) {
  fake.set("CLSS", "1");
  fake.set("INPT", "32");
  projector->enable();
  ASSERT_TRUE(isHeard()) << projector->status().message;
  EXPECT_EQ(projector->input(), "Digital 2") << "it has no names";
  EXPECT_GE(fake.asked("%1INPT ?"), 1u);
  EXPECT_EQ(fake.asked("%2INPT ?") + fake.asked("%2FREZ ?"), 0u);
  EXPECT_TRUE(projector->selectInput("Digital 1"));
  EXPECT_TRUE(eventually([&] { return timesTold("%1INPT 31") == 1; }));
}

TEST_F(PhPjLinkTest, TakesAPasswordOldAndNew) {
  for (const auto kind :
       {FakeProjector::Lock::Sha256, FakeProjector::Lock::Md5}) {
    fake.lock(kind);
    projector->setTestPassword(kPassword);
    projector->enable();
    EXPECT_TRUE(isHeard()) << projector->status().message;
    EXPECT_TRUE(projector->muteVideo(true));
    EXPECT_TRUE(eventually([&] { return fake.get("AVMT") == "11"; }));
    fake.set("AVMT", "30");
    projector->disable();
    EXPECT_FALSE(projector->state().isOnline);
  }
}

TEST_F(PhPjLinkTest, AWrongPasswordIsNotTriedAgain) {
  fake.lock(FakeProjector::Lock::Sha256);
  projector->enable();
  EXPECT_TRUE(says("wants a password"));
  projector->setTestPassword("wrong");
  EXPECT_TRUE(says("refused the password"));
  const int sessions = fake.sessions();
  std::this_thread::sleep_for(200ms);
  EXPECT_EQ(fake.sessions(), sessions) << "it may lock itself";
  EXPECT_EQ(projector->status().actions, std::vector<std::string>{"test"});
  projector->setTestPassword(kPassword);
  EXPECT_TRUE(isHeard()) << projector->status().message;
}

TEST_F(PhPjLinkTest, WhatItCannotTakeYetWaits) {
  fake.set("slowly", "");
  fake.set("POWR", "0");
  EXPECT_FALSE(projector->setPower(true)) << "nobody would send it";
  projector->enable();
  ASSERT_TRUE(isHeard());
  EXPECT_EQ(projector->power(), PhPjLinkPower::Off);

  EXPECT_TRUE(projector->setPower(true));
  EXPECT_TRUE(projector->selectInput("HDMI 1"));
  EXPECT_TRUE(projector->selectInput("HDMI 2")) << "the newest counts";
  EXPECT_TRUE(says("Warming up; what it was told waits"));
  EXPECT_EQ(timesTold("%1POWR 1"), 1u);
  fake.set("POWR", "1");
  EXPECT_TRUE(says("On, HDMI 2."));
  EXPECT_EQ(fake.get("INPT"), "32");
  EXPECT_EQ(timesTold("%2INPT 31"), 0u);

  // Somebody takes the remote control: it is left at that.
  const size_t told = fake.told().size();
  fake.set("INPT", "11");
  EXPECT_TRUE(says("On, PC."));
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(fake.told().size(), told);
}

TEST_F(PhPjLinkTest, WhatItWillNotDoIsSaid) {
  projector->enable();
  ASSERT_TRUE(isHeard());
  EXPECT_TRUE(projector->selectInput("Scart"));
  EXPECT_TRUE(says("It has no input 'Scart'."));
  EXPECT_EQ(projector->status().severity, PhSeverity::Warning);
  EXPECT_TRUE(projector->selectInput("51"));
  EXPECT_TRUE(says("It cannot show that input."));
  EXPECT_TRUE(projector->selectInput("PC"));
  EXPECT_TRUE(says("On, PC."));
  EXPECT_EQ(projector->status().severity, PhSeverity::Ok);
  EXPECT_EQ(timesTold("%2INPT 51"), 1u);
  EXPECT_TRUE(projector->stepVolume(true));
  EXPECT_TRUE(projector->stepVolume(true));
  EXPECT_TRUE(eventually([&] { return timesTold("%2SVOL 1") == 2; }));
}

TEST_F(PhPjLinkTest, ItsSwitchesAreActuators) {
  projector->enable();
  ASSERT_TRUE(isHeard());
  EXPECT_EQ(projector->actuatorOptions(),
            "Power\nVideo Mute\nAudio Mute\nFreeze");
  EXPECT_TRUE(projector->commandActuator("Audio Mute", 1.0f));
  EXPECT_TRUE(eventually(
      [&] { return projector->actuatorFeedback("Audio Mute") == 1.0f; }));
  EXPECT_EQ(fake.get("AVMT"), "21");
  EXPECT_EQ(projector->state().videoMute, false);
  EXPECT_TRUE(projector->commandActuator("Freeze", 1.0f));
  EXPECT_TRUE(eventually([&] { return fake.get("FREZ") == "1"; }));
}

TEST_F(PhPjLinkTest, TheLastCommandIsSentAsItIsLetGo) {
  projector->enable();
  ASSERT_TRUE(isHeard());
  EXPECT_TRUE(projector->setPower(false));
  projector->disable();
  EXPECT_EQ(fake.get("POWR"), "0");
}

TEST_F(PhPjLinkTest, IsSentWhatItMissedOnceItIsThere) {
  const auto later = std::make_shared<PhPjLinkResource>();
  uint16_t port = 0;
  {
    PhTcpListener listener;
    listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
    port = listener.localEndpoint().port();
  }
  later->setHost("127.0.0.1");
  later->setPort(port);
  later->setTestPace(30ms);
  later->enable();
  EXPECT_TRUE(later->muteVideo(true));
  EXPECT_FALSE(later->stepVolume(true)) << "now or not at all";
  EXPECT_TRUE(eventually(
      [&] { return later->status().severity == PhSeverity::Error; }, 10s));
  const auto start = std::chrono::steady_clock::now();
  later->disable();
  EXPECT_LT(std::chrono::steady_clock::now() - start, 2s)
      << "one that is not there is not waited for";
}

TEST_F(PhPjLinkTest, ANodeSwitchesItAndHearsOfIt) {
  fake.set("slowly", "");
  fake.set("POWR", "0");
  auto graph = std::make_shared<PhGraph>();
  auto node = std::make_shared<PhPjLinkNode>();
  graph->addNode(node);
  node->setProjector(projector);
  node->setSource("HDMI 2");
  projector->enable();
  ASSERT_TRUE(isHeard());
  EXPECT_EQ(node->sourceOptions(), "") << "it tells its inputs once it is on";
  node->startNode();
  const auto steps = [&](const std::function<bool()> &done) {
    return eventually([&] {
      node->process();
      return done();
    });
  };
  const auto said = [&](const char *pin) {
    return node->findOutput(pin)->value().toString();
  };
  const auto fired = [&](const char *pin) {
    return node->findOutput(pin)->revision();
  };
  const auto onBefore = fired("turnedOn");
  EXPECT_TRUE(steps([&] { return said("state") == "off"; }));
  EXPECT_TRUE(fake.told().empty()) << "nothing is wired";
  node->findInput("turnOn")->setValue(PhVariant(std::string("1")));
  node->findInput("select")->setValue(PhVariant(std::string("1")));
  node->findInput("videoMute")->setValue(PhVariant(true));
  EXPECT_TRUE(steps([&] { return said("state") == "warming up"; }));
  EXPECT_EQ(fired("turnedOn"), onBefore) << "not there yet";
  fake.set("POWR", "1");
  EXPECT_TRUE(steps([&] { return fired("turnedOn") != onBefore; }));
  EXPECT_TRUE(steps([&] { return said("shown") == "HDMI 2"; }));
  EXPECT_TRUE(eventually([&] { return fake.get("AVMT") == "11"; }));
  EXPECT_EQ(node->findOutput("lampHours")->value().toReal(), 4500.0);

  const auto offBefore = fired("turnedOff");
  fake.set("POWR", "0");
  EXPECT_TRUE(steps([&] { return fired("turnedOff") != offBefore; }));
  EXPECT_EQ(timesTold("%1POWR 1"), 1u);
  node->stopNode();
}

TEST(PhPjLinkResource, ItsSettingsAreSaved) {
  PhPjLinkResource written;
  written.setHost("stage-left.local");
  written.setPort(4353);
  written.setCredential("projector");
  written.setPollInterval(20.0);
  written.setTestPassword("secret");
  auto *type = PhTypeRegistry::getType<PhPjLinkResource>();
  const PhArchive file = PhReflectionArchive::save(&written, type);
  PhPjLinkResource read;
  PhReflectionArchive::load(&read, type, file);
  EXPECT_EQ(read.host(), "stage-left.local");
  EXPECT_EQ(read.port(), 4353);
  EXPECT_EQ(read.credential(), "projector");
  EXPECT_EQ(read.pollInterval(), 20.0);
}
