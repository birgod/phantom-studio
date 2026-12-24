#include <graph/PhGraphPort.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <render/PhDrawing.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhEtherDream.hpp"
#include "PhIdn.hpp"
#include "PhLaserNodes.hpp"
#include "PhLaserOutputResource.hpp"
#include "PhLaserSimulators.hpp"

#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <thread>

#include <gtest/gtest.h>

using namespace std::chrono_literals;

namespace {

bool eventually(const std::function<bool()> &done,
                std::chrono::milliseconds within = 4s) {
  const auto end = std::chrono::steady_clock::now() + within;
  while (std::chrono::steady_clock::now() < end) {
    if (done())
      return true;
    std::this_thread::sleep_for(2ms);
  }
  return done();
}

std::shared_ptr<const PhLaserLines> square(float half = 1.0f) {
  return std::make_shared<const PhLaserLines>(PhLaserLines{
      {{{-half, -half}, {half, -half}, {half, half}, {-half, half}},
       {PhColor(1.0f, 0.5f, 0.0f, 1.0f)},
       true}});
}

// A device in use, and somebody who draws the same all the time, as a graph
// does.
class Show {
public:
  PhLaserOutputResource device;

  Show(PhLaserProtocol protocol, uint16_t port) {
    device.setProtocol(protocol);
    device.setHost("127.0.0.1");
    device.setPort(port);
    device.enable();
  }
  ~Show() {
    hush();
    device.disable();
  }
  void draw(std::shared_ptr<const PhLaserLines> lines) {
    hush();
    _drawer = std::jthread([this, lines](std::stop_token stop) {
      while (!stop.stop_requested()) {
        device.show(this, lines);
        std::this_thread::sleep_for(10ms);
      }
    });
  }
  // It says no more, and does not take back what it drew.
  void hush() {
    if (_drawer.joinable()) {
      _drawer.request_stop();
      _drawer.join();
    }
  }

private:
  std::jthread _drawer;
};

// The light of what was played went where it should, and no further.
void expectSquare(const std::vector<Lit> &played, float half) {
  size_t lit = 0;
  float left = 1.0f, right = -1.0f;
  for (const Lit &p : played) {
    if (!p.isLit())
      continue;
    ++lit;
    EXPECT_NEAR(std::max(std::abs(p.x), std::abs(p.y)), half, 1e-3f);
    left = std::min(left, p.x);
    right = std::max(right, p.x);
  }
  EXPECT_GT(lit, 500u);
  EXPECT_NEAR(left, -half, 1e-3f);
  EXPECT_NEAR(right, half, 1e-3f);
}

// ── The packets, spelled out from the descriptions ─────────────────────────

TEST(PhEtherDream, SpellsItsCommandsAsTheProtocolDoes) {
  EXPECT_EQ(PhEtherDream::beginCommand(30000),
            std::string("b\x00\x00\x30\x75\x00\x00", 7));
  const std::string data =
      PhEtherDream::dataCommand({{1.0f, -1.0f, 1.0f, 0.0f, 0.5f}});
  EXPECT_EQ(data, std::string("d\x01\x00"                 // one point
                              "\x00\x00"                  // nothing special
                              "\xFF\x7F\x01\x80"          // right, down
                              "\xFF\xFF\x00\x00\x00\x80"  // red, green, blue
                              "\xFF\xFF\x00\x00\x00\x00", // all, and no more
                              21));
}

TEST(PhEtherDream, ReadsWhatItSaysOfItself) {
  const std::string said("\x00\x04\xA3\x12\x34\x56" // its address
                         "\x02\x00\x02\x00"         // versions
                         "\x08\x07"                 // 1800 points
                         "\xA0\x86\x01\x00"         // 100000 a second
                         "\x02\x03\x02\x00\x01\x00\x01\x00\x00\x00"
                         "\x20\x03\x30\x75\x00\x00\x07\x00\x00\x00",
                         36);
  const auto hello = PhEtherDream::readHello(said);
  ASSERT_TRUE(hello);
  EXPECT_EQ(hello->name, "Ether Dream 123456");
  EXPECT_EQ(hello->capacity, 1800);
  EXPECT_EQ(hello->mostRate, 100000u);
  EXPECT_EQ(hello->status.engine, PhEtherDream::Engine::Stopped);
  EXPECT_EQ(hello->status.playback, PhEtherDream::Playback::Playing);
  EXPECT_EQ(hello->status.fullness, 800);
  EXPECT_EQ(hello->status.rate, 30000u);
  EXPECT_FALSE(PhEtherDream::readHello(said.substr(0, 35)));
}

TEST(PhIdn, SpellsAWaveAsTheStandardDoes) {
  const std::string wave =
      PhIdn::wave(0x01020304, 1000, {{1.0f, -1.0f, 1.0f, 0.0f, 0.5f}}, true, 3);
  EXPECT_EQ(wave, std::string("\x00\x27\xC0\x01" // 39, set up here
                              "\x01\x02\x03\x04" // when
                              "\x04\x01\x03\x01" // four words, to 3
                              "\x42\x00\x40\x10\x42\x10\x40\x10"
                              "\x52\x7E\x52\x14\x51\xCC\x00\x00"
                              "\x00\x00\x03\xE8" // a millisecond
                              "\x7F\xFF\x80\x01" // right, down
                              "\xFF\x00\x80",    // red, green, blue
                              39));
  EXPECT_EQ(PhIdn::packet(PhIdn::Command::Abort, 0x1234),
            std::string("\x46\x00\x12\x34", 4));
}

// ── Ether Dream ────────────────────────────────────────────────────────────

TEST(PhLaserEtherDream, IsDarkUntilItIsArmedAndThenDraws) {
  SimulatedEtherDream projector;
  Show show(PhLaserProtocol::EtherDream, projector.port());
  show.draw(square());
  ASSERT_TRUE(eventually([&] { return show.device.isStreaming(); }));
  std::this_thread::sleep_for(300ms);
  EXPECT_EQ(projector.count(), 0u);
  EXPECT_EQ(projector.playback, SimulatedEtherDream::Idle);

  show.device.setBrightness(0.25f);
  show.device.setArmed(true);
  ASSERT_TRUE(eventually([&] { return projector.litSince(0.0) > 5000; }));
  EXPECT_EQ(projector.rate, 20000u);
  const auto played = projector.played();
  EXPECT_FALSE(played.front().isLit());
  expectSquare(played, 0.5f);
  for (const Lit &p : played) {
    EXPECT_LE(p.r, 0.2501f);
    EXPECT_LE(p.g, 0.1251f);
    EXPECT_EQ(p.b, 0.0f);
  }
  EXPECT_TRUE(eventually([&] {
    return show.device.status().severity == PhSeverity::Ok;
  })) << show.device.status().message;
  EXPECT_TRUE(projector.faults().empty());
}

TEST(PhLaserEtherDream, NeverRunsDry) {
  SimulatedEtherDream projector;
  Show show(PhLaserProtocol::EtherDream, projector.port());
  show.device.setPointRate(30000);
  show.device.setArmed(true);
  // Another picture all the time.
  for (int i = 0; i < 100; ++i) {
    show.device.show(this, square(0.5f + 0.004f * static_cast<float>(i)));
    std::this_thread::sleep_for(15ms);
  }
  EXPECT_GT(projector.count(), 30000u);
  EXPECT_EQ(projector.underflows, 0);
  // And the beam never leapt.
  const auto played = projector.played();
  float longest = 0.0f;
  for (size_t i = 1; i < played.size(); ++i)
    longest = std::max(longest, std::hypot(played[i].x - played[i - 1].x,
                                           played[i].y - played[i - 1].y));
  EXPECT_LE(longest, 0.081f);
}

TEST(PhLaserEtherDream, DisarmingIsDarkWithinAMoment) {
  SimulatedEtherDream projector;
  Show show(PhLaserProtocol::EtherDream, projector.port());
  show.draw(square());
  show.device.setArmed(true);
  ASSERT_TRUE(eventually([&] { return projector.litSince(0.0) > 1000; }));
  const double at = projector.now();
  show.device.setArmed(false);
  ASSERT_TRUE(eventually(
      [&] { return projector.playback == SimulatedEtherDream::Idle; }));
  EXPECT_LT(projector.now() - at, 0.05);
  const double after = projector.now();
  std::this_thread::sleep_for(200ms);
  EXPECT_EQ(projector.litSince(after), 0u);
}

TEST(PhLaserEtherDream, AnEmergencyStopHoldsUntilItIsArmedAgain) {
  SimulatedEtherDream projector;
  Show show(PhLaserProtocol::EtherDream, projector.port());
  show.draw(square());
  show.device.setArmed(true);
  ASSERT_TRUE(eventually([&] { return projector.litSince(0.0) > 1000; }));
  show.device.emergencyStop();
  EXPECT_FALSE(show.device.armed());
  ASSERT_TRUE(eventually(
      [&] { return projector.engine == SimulatedEtherDream::Stopped; }));
  const double after = projector.now();
  EXPECT_TRUE(eventually(
      [&] { return show.device.status().severity == PhSeverity::Error; }));
  EXPECT_EQ(projector.litSince(after), 0u);

  show.device.setArmed(true);
  EXPECT_TRUE(eventually([&] { return projector.litSince(after) > 100; }));
}

TEST(PhLaserEtherDream, ItsOwnStopIsNotTakenBackByItself) {
  SimulatedEtherDream projector;
  Show show(PhLaserProtocol::EtherDream, projector.port());
  show.draw(square());
  show.device.setArmed(true);
  ASSERT_TRUE(eventually([&] { return projector.litSince(0.0) > 1000; }));
  // Somebody presses the button on it, and lets it go.
  projector.engine = SimulatedEtherDream::Stopped;
  projector.playback = SimulatedEtherDream::Idle;
  const double after = projector.now();
  std::this_thread::sleep_for(500ms);
  EXPECT_EQ(projector.engine, SimulatedEtherDream::Stopped);
  EXPECT_LE(projector.litSince(after + 0.01), 0u);
  EXPECT_EQ(show.device.status().severity, PhSeverity::Error);
  show.device.setArmed(false);
  show.device.setArmed(true);
  EXPECT_TRUE(eventually(
      [&] { return projector.engine == SimulatedEtherDream::Ready; }));
}

TEST(PhLaserEtherDream, ComesBackAfterTheCableWasPulled) {
  SimulatedEtherDream projector;
  Show show(PhLaserProtocol::EtherDream, projector.port());
  show.draw(square());
  show.device.setArmed(true);
  ASSERT_TRUE(eventually([&] { return projector.litSince(0.0) > 1000; }));
  projector.hangUp();
  ASSERT_TRUE(eventually([&] { return projector.connections == 2; }));
  const double after = projector.now();
  EXPECT_TRUE(eventually([&] { return projector.litSince(after) > 1000; }));
}

TEST(PhLaserEtherDream, AnotherPointRateBeginsAnew) {
  SimulatedEtherDream projector;
  Show show(PhLaserProtocol::EtherDream, projector.port());
  show.draw(square());
  show.device.setArmed(true);
  ASSERT_TRUE(eventually([&] { return projector.rate == 20000; }));
  show.device.setPointRate(12000);
  EXPECT_TRUE(eventually([&] { return projector.rate == 12000; }));
  EXPECT_EQ(projector.underflows, 0);
}

TEST(PhLaserEtherDream, IsDarkWhenNobodyDrawsAnyMore) {
  SimulatedEtherDream projector;
  Show show(PhLaserProtocol::EtherDream, projector.port());
  show.draw(square());
  show.device.setArmed(true);
  ASSERT_TRUE(eventually([&] { return projector.litSince(0.0) > 1000; }));
  show.hush(); // the graph hangs
  const double at = projector.now();
  std::this_thread::sleep_for(1600ms);
  EXPECT_GT(projector.litSince(at), 0u); // a moment is no reason
  EXPECT_EQ(projector.litSince(at + 1.4), 0u);
  EXPECT_EQ(projector.playback, SimulatedEtherDream::Playing);
}

TEST(PhLaserEtherDream, NotInUseItIsDarkAndNoLongerArmed) {
  SimulatedEtherDream projector;
  Show show(PhLaserProtocol::EtherDream, projector.port());
  show.draw(square());
  show.device.setArmed(true);
  ASSERT_TRUE(eventually([&] { return projector.litSince(0.0) > 1000; }));
  show.device.disable();
  EXPECT_FALSE(show.device.armed());
  EXPECT_TRUE(eventually(
      [&] { return projector.playback == SimulatedEtherDream::Idle; }, 100ms));
  show.device.enable();
}

TEST(PhLaserEtherDream, IsFoundWhereItSaysItIs) {
  PhUdpSocket probe;
  probe.bind(PhEndpoint(PhIpAddress::loopback(), 0));
  const uint16_t port = probe.localEndpoint().port();
  probe.close();
  Show show(PhLaserProtocol::EtherDream, port);
  show.device.setHost("");
  std::string hello("\x00\x04\xA3\x12\x34\x56\x02\x00\x02\x00\x08\x07"
                    "\xA0\x86\x01\x00",
                    16);
  hello += std::string(20, '\0');
  PhUdpSocket said;
  said.open();
  ASSERT_TRUE(eventually([&] {
    said.sendTo(hello.data(), hello.size(),
                PhEndpoint(PhIpAddress::loopback(), port));
    return !show.device.status().actions.empty();
  }));
  EXPECT_NE(show.device.status().message.find("Ether Dream 123456"),
            std::string::npos);
  show.device.useFound();
  EXPECT_EQ(show.device.host(), "127.0.0.1");
}

// ── IDN ────────────────────────────────────────────────────────────────────

TEST(PhLaserIdn, IsDarkUntilItIsArmedAndThenDraws) {
  SimulatedIdn projector;
  Show show(PhLaserProtocol::Idn, projector.port());
  show.device.setService(2);
  show.draw(square());
  ASSERT_TRUE(eventually([&] { return show.device.isStreaming(); }));
  std::this_thread::sleep_for(300ms);
  EXPECT_EQ(projector.messages, 0);

  show.device.setBrightness(0.5f);
  show.device.setArmed(true);
  ASSERT_TRUE(eventually([&] { return projector.litSince(0.0) > 5000; }));
  expectSquare(projector.played(), 0.5f);
  EXPECT_FALSE(projector.played().front().isLit());
  EXPECT_EQ(projector.played().front().x, 0.0f);
  EXPECT_EQ(projector.service, 2);
  EXPECT_NEAR(projector.frequency, 20000.0, 1.0);
  for (const Lit &p : projector.played())
    EXPECT_LE(p.r, 0.505f);
  EXPECT_TRUE(projector.faults().empty())
      << (projector.faults().empty() ? "" : projector.faults().front());
  EXPECT_NE(show.device.status().message.find("Simulated"), std::string::npos)
      << show.device.status().message;
}

TEST(PhLaserIdn, KeepsTimeAtAnyRate) {
  for (const int rate : {1000, 7001, 30000, 100000}) {
    SimulatedIdn projector;
    Show show(PhLaserProtocol::Idn, projector.port());
    show.device.setPointRate(rate);
    show.draw(square());
    show.device.setArmed(true);
    ASSERT_TRUE(eventually([&] { return projector.count() > 0; }));
    const size_t before = projector.count();
    const double from = projector.now();
    std::this_thread::sleep_for(500ms);
    const double counted = static_cast<double>(projector.count() - before) /
                           (projector.now() - from);
    EXPECT_NEAR(counted, rate, rate * 0.1);
    EXPECT_NEAR(projector.frequency, rate, rate * 0.001);
    EXPECT_EQ(projector.gaps(), 0);
    EXPECT_TRUE(projector.faults().empty());
  }
}

TEST(PhLaserIdn, StopsAtOnceAndSaysSo) {
  SimulatedIdn projector;
  Show show(PhLaserProtocol::Idn, projector.port());
  show.draw(square());
  show.device.setArmed(true);
  ASSERT_TRUE(eventually([&] { return projector.litSince(0.0) > 1000; }));
  show.device.emergencyStop();
  ASSERT_TRUE(eventually([&] { return !projector.isOpen; }, 100ms));
  const double after = projector.now();
  std::this_thread::sleep_for(200ms);
  EXPECT_GE(projector.aborts, 1);
  EXPECT_EQ(projector.litSince(after), 0u);
}

TEST(PhLaserIdn, SaysWhyItIsNotTaken) {
  SimulatedIdn projector;
  projector.result = 0xEC;
  Show show(PhLaserProtocol::Idn, projector.port());
  show.draw(square());
  show.device.setArmed(true);
  ASSERT_TRUE(eventually([&] {
    return show.device.status().message == "Something else uses the projector.";
  }));
  // It is asked again, once the other is gone.
  projector.result = 0x00;
  EXPECT_TRUE(eventually([&] { return projector.litSince(0.0) > 100; }));

  projector.status = 0x41;
  EXPECT_TRUE(eventually([&] {
    return show.device.status().message ==
           "The projector is off, or in emergency stop.";
  }));
  EXPECT_FALSE(projector.isOpen);
}

TEST(PhLaserIdn, OneThatNoLongerAnswersIsSaidToBeGone) {
  SimulatedIdn projector;
  Show show(PhLaserProtocol::Idn, projector.port());
  ASSERT_TRUE(eventually([&] { return show.device.isStreaming(); }));
  projector.isDeaf = true;
  EXPECT_TRUE(eventually([&] { return !show.device.isStreaming(); }));
  projector.isDeaf = false;
  EXPECT_TRUE(eventually([&] { return show.device.isStreaming(); }));
}

// ── The device ─────────────────────────────────────────────────────────────

TEST(PhLaserOutput, IsNeverArmedByWhatIsSaved) {
  PhLaserOutputResource device;
  EXPECT_FALSE(device.armed());
  auto *type = PhTypeRegistry::getType<PhLaserOutputResource>();
  ASSERT_TRUE(type);
  for (const char *name : {"armed", "showsFrame", "showsGrid"}) {
    const auto *property = type->findProperty(name);
    ASSERT_TRUE(property) << name;
    EXPECT_TRUE(property->meta(PhMeta::Transient)) << name;
  }
  // Where the corners are is what took the time.
  for (const char *name :
       {"topLeft", "topRight", "bottomRight", "bottomLeft", "wall"}) {
    const auto *property = type->findProperty(name);
    ASSERT_TRUE(property) << name;
    EXPECT_FALSE(property->meta(PhMeta::Transient)) << name;
  }
}

TEST(PhLaserOutput, AnotherProjectorIsNotArmedWithTheFirst) {
  PhLaserOutputResource device;
  device.setArmed(true);
  device.setProtocol(PhLaserProtocol::Idn);
  EXPECT_FALSE(device.armed());
  device.setArmed(true);
  device.setHost("10.0.0.9");
  EXPECT_FALSE(device.armed());
}

TEST(PhLaserOutput, WhatSeveralDrawIsOnePicture) {
  PhLaserOutputResource device;
  const int one = 0, other = 0;
  device.show(&one, square());
  device.show(&other, square(0.5f));
  EXPECT_EQ(device.plan()->lines, 2u);
  device.takeBack(&one);
  EXPECT_EQ(device.plan()->lines, 1u);
  device.takeBack(&other);
  EXPECT_TRUE(device.plan()->empty());
  EXPECT_EQ(device.refresh(), 0.0f);
}

TEST(PhLaserOutput, TheSimulatedOneDrawsAndSaysSo) {
  PhLaserOutputResource device;
  device.enable();
  EXPECT_TRUE(eventually([&] {
    return device.status().message.find("dark") != std::string::npos;
  }));
  device.setArmed(true);
  const auto lines = square();
  EXPECT_TRUE(eventually([&] {
    device.show(&device, lines);
    return device.status().severity == PhSeverity::Ok;
  })) << device.status().message;
  // A dot alone is a beam that stands.
  const auto dot = std::make_shared<const PhLaserLines>(
      PhLaserLines{{{{0.0f, 0.2f}}, {PhColor(1.0f, 1.0f, 1.0f, 1.0f)}, false}});
  EXPECT_TRUE(eventually([&] {
    device.show(&device, dot);
    return device.status().message.find("stood still") != std::string::npos;
  }));
  device.disable();
}

TEST(PhLaserOutput, CornersMoveThePictureAndNotTheZones) {
  PhLaserOutputResource device;
  device.setSize({1.0f, 1.0f});
  device.setTopRight({0.6f, 0.5f});
  device.setBottomRight({0.6f, -0.5f});
  device.setZones({{{0.6f, 0.0f}, {0.1f, 0.4f}}});
  device.show(&device, square());
  float right = -1.0f;
  for (const PhLaserPoint &p : device.preview()) {
    if (!p.isLit())
      continue;
    right = std::max(right, p.x);
    EXPECT_FALSE(p.x > 0.55f && std::abs(p.y) < 0.2f) << p.x << " " << p.y;
  }
  EXPECT_NEAR(right, 0.6f, 1e-3f);
}

TEST(PhLaserOutput, CornersThatCrossOverDrawNothingAndSaySo) {
  PhLaserOutputResource device;
  device.enable();
  device.setArmed(true);
  device.setTopLeft({1.0f, -1.0f});
  const auto lines = square();
  EXPECT_TRUE(eventually([&] {
    device.show(&device, lines);
    return device.status().severity == PhSeverity::Error;
  }));
  EXPECT_TRUE(device.plan()->empty());
  EXPECT_EQ(device.status().actions, std::vector<std::string>{"resetCorners"});
  device.resetCorners();
  device.show(&device, lines);
  EXPECT_FALSE(device.plan()->empty());
  EXPECT_TRUE(eventually([&] {
    device.show(&device, lines);
    return device.status().severity == PhSeverity::Ok;
  })) << device.status().message;
  device.disable();
}

TEST(PhLaserOutput, TheFrameIsThereInPlaceOfThePictureWhileItIsInUse) {
  PhLaserOutputResource device;
  device.enable();
  device.show(&device, square());
  const auto before = device.plan()->points.size();
  device.setShowsFrame(true);
  EXPECT_EQ(device.plan()->lines, 5u);
  // It is no larger than the picture is allowed to be.
  for (const PhLaserPoint &p : device.plan()->points)
    EXPECT_LE(std::max(std::abs(p.x), std::abs(p.y)), 0.5001f);
  device.setShowsFrame(false);
  EXPECT_EQ(device.plan()->points.size(), before);
  device.setShowsFrame(true);
  device.disable();
  EXPECT_FALSE(device.showsFrame());
}

TEST(PhLaserOutput, AWallIsFittedPointByPoint) {
  PhLaserOutputResource device;
  device.enable();
  device.show(&device, square());
  const auto before = device.plan()->points;
  device.setWallGrid({5, 4});
  EXPECT_EQ(device.plan()->points, before);
  device.setWallPoint({9, 0});
  EXPECT_EQ(device.wallPoint(), (PhVector2i{5, 1}));
  device.setWallPoint({3, 2});
  device.setWallMove({0.1f, -0.2f});
  EXPECT_EQ(device.wall().moves[7], (PhVector2f{0.1f, -0.2f}));
  EXPECT_NE(device.plan()->points, before);
  device.setWallPoint({4, 2});
  EXPECT_EQ(device.wallMove(), (PhVector2f{0.0f, 0.0f}));

  // The grid is there in place of the picture, or the frame is.
  device.setShowsFrame(true);
  device.setShowsGrid(true);
  EXPECT_FALSE(device.showsFrame());
  EXPECT_EQ(device.plan()->lines, 10u); // 5, 4 and the ring
  float widest = 0.0f;
  for (const PhLaserPoint &p : device.plan()->points)
    widest = std::max(widest, std::abs(p.x));
  EXPECT_NEAR(widest, 1.0f, 1e-3f);
  // Another point has its ring elsewhere.
  const auto here = device.plan()->points;
  device.setWallPoint({2, 3});
  EXPECT_NE(device.plan()->points, here);
  device.setShowsFrame(true);
  EXPECT_FALSE(device.showsGrid());
  device.setShowsGrid(true);
  device.disable();
  EXPECT_FALSE(device.showsGrid());

  // Fewer points may leave out the one that was chosen.
  device.setWallPoint({5, 4});
  device.setWallGrid({2, 2});
  EXPECT_EQ(device.wallPoint(), (PhVector2i{2, 2}));
  device.setWallMove({0.3f, 0.0f});
  device.resetWall();
  EXPECT_TRUE(device.wall().isFlat());
  EXPECT_EQ(device.wallGrid(), (PhVector2i{2, 2}));
}

TEST(PhLaserOutput, AWallIsThereAgainWhenItIsOpened) {
  auto *type = PhTypeRegistry::getType<PhLaserOutputResource>();
  ASSERT_TRUE(type);
  PhLaserOutputResource device;
  device.setWallGrid({4, 5});
  device.setWallRound(false);
  device.setWallPoint({4, 5});
  device.setWallMove({0.25f, -0.125f});
  device.setShowsGrid(true);
  const PhArchive saved = PhReflectionArchive::save(&device, type);
  PhLaserOutputResource opened;
  ASSERT_TRUE(PhReflectionArchive::load(&opened, type, saved));
  EXPECT_EQ(opened.wall(), device.wall());
  EXPECT_EQ(opened.wallGrid(), (PhVector2i{4, 5}));
  EXPECT_FALSE(opened.isWallRound());
  EXPECT_FALSE(opened.showsGrid());
}

TEST(PhLaserOutput, AWallMovesThePictureAndNotTheZones) {
  PhLaserOutputResource device;
  device.setSize({1.0f, 1.0f});
  device.setWallPoint({3, 2});
  device.setWallMove({-0.4f, 0.0f});
  device.setZones({{{0.6f, 0.0f}, {0.1f, 0.4f}}});
  device.show(&device, square());
  float middle = 1.0f;
  for (const PhLaserPoint &p : device.preview()) {
    if (!p.isLit())
      continue;
    EXPECT_FALSE(std::abs(p.x - 0.6f) < 0.05f && std::abs(p.y) < 0.2f)
        << p.x << " " << p.y;
    if (p.x > 0.0f && std::abs(p.y) < 0.5f)
      middle = std::min(middle, p.x);
  }
  EXPECT_LT(middle, 0.75f);
}

TEST(PhLaserOutput, ThePreviewHasTheZonesAndFullLight) {
  PhLaserOutputResource device;
  device.setBrightness(0.1f);
  device.setZones({{{0.5f, 0.0f}, {0.2f, 0.4f}}});
  device.show(&device, square());
  const auto points = device.preview();
  size_t lit = 0;
  for (const PhLaserPoint &p : points) {
    if (!p.isLit())
      continue;
    ++lit;
    EXPECT_FLOAT_EQ(p.r, 1.0f);
    EXPECT_FALSE(p.x > 0.4f && std::abs(p.y) < 0.2f) << p.x << " " << p.y;
  }
  EXPECT_GT(lit, 100u);
}

// ── The nodes ──────────────────────────────────────────────────────────────

TEST(PhLaserNodes, ADrawingGoesToTheProjectorAndComesBackAsAPreview) {
  auto device = std::make_shared<PhLaserOutputResource>();
  PhLaserSendNode send;
  send.setDevice(device);
  send.setSize({200.0f, 200.0f});
  auto drawing = std::make_shared<PhDrawing>();
  drawing->line({{0.0f, 100.0f}, {200.0f, 100.0f}}, 2.0f,
                PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  drawing->parts();
  send.findInput("drawing")->setValue(PhVariant(drawing));
  send.process();
  EXPECT_EQ(device->plan()->lines, 1u);
  EXPECT_GT(send.findOutput("refresh")->value().toDouble(), 10.0);

  PhLaserPreviewNode preview;
  preview.setDevice(device);
  preview.setSize({400.0f, 400.0f});
  preview.process();
  auto shown = preview.findOutput("drawing")->value().getAs<PhDrawing>();
  ASSERT_TRUE(shown);
  ASSERT_EQ(shown->count(), 1u);
  const PhDrawing::Mark &mark = shown->parts().front()->front();
  float left = 400.0f, right = 0.0f;
  for (const PhVector2f &p : mark.points) {
    left = std::min(left, p.x());
    right = std::max(right, p.x());
    EXPECT_NEAR(p.y(), 200.0f, 0.01f);
  }
  EXPECT_NEAR(left, 100.0f, 0.1f); // half of what it reaches
  EXPECT_NEAR(right, 300.0f, 0.1f);
  preview.setShowsJumps(true);
  preview.process();
  shown = preview.findOutput("drawing")->value().getAs<PhDrawing>();
  EXPECT_GT(shown->count(), 1u);

  // Letters along their middle, and around them again.
  auto letters = std::make_shared<PhDrawing>();
  letters->text("HH", {100.0f, 100.0f}, 60.0f, PhColor(1.0f, 1.0f, 1.0f, 1.0f),
                PhTextAlign::Center);
  letters->parts();
  send.findInput("drawing")->setValue(PhVariant(letters));
  send.process();
  if (device->plan()->lines > 0) { // where there is a font
    EXPECT_EQ(device->plan()->lines, 2u);
    send.setDrawsMiddle(true);
    send.process();
    EXPECT_GT(device->plan()->lines, 2u);
    send.setDrawsMiddle(false);
    send.process();
    EXPECT_EQ(device->plan()->lines, 2u);
  }

  send.onStop();
  EXPECT_TRUE(device->plan()->empty());
  preview.process();
  EXPECT_TRUE(
      preview.findOutput("drawing")->value().getAs<PhDrawing>()->empty());
}

} // namespace
