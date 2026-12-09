#include <device/actuator/PhActuator.hpp>
#include <device/sensor/PhSensors.hpp>
#include <network/PhHttpServer.hpp>
#include <network/PhIpAddress.hpp>
#include "PhPanasonicPtzResource.hpp"

#include <chrono>
#include <cmath>
#include <format>
#include <memory>
#include <mutex>
#include <numbers>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// No camera is needed: a fake one answers as the Interface Specifications say.
namespace {

constexpr double kRadian = std::numbers::pi / 180.0;
constexpr double kUnits = 65536.0 / 540.0;

template <typename Predicate> bool waitFor(Predicate done, int ms = 3000) {
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (!done()) {
    if (std::chrono::steady_clock::now() > until)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return true;
}

struct FakeHead {
  std::mutex mutex;
  int pan = 0x8000;
  int tilt = 0x8000;
  int zoom = 0x555;
  int focus = 0xFFF;
  int iris = 0x555;
  bool autoFocus = false;
  std::vector<std::string> commands;
  std::vector<std::chrono::steady_clock::time_point> times;
  PhHttpServer server;

  FakeHead() {
    server.get("/cgi-bin/aw_ptz", [this](const PhHttpServer::Request &request,
                                         PhHttpServer::Reply &reply) {
      if (request.param("res") != "1") {
        reply.set(200, "ER2:");
        return;
      }
      reply.set(200, handle(request.param("cmd")));
    });
    EXPECT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  }
  ~FakeHead() { server.stop(); }

  std::string handle(const std::string &command) {
    std::lock_guard lock(mutex);
    commands.push_back(command);
    times.push_back(std::chrono::steady_clock::now());
    if (command == "#APC")
      return std::format("aPC{:04X}{:04X}", pan, tilt);
    if (command == "#LPI")
      return std::format("lPI{:03X}{:03X}{:03X}", zoom, focus, iris);
    if (command == "#D1")
      return std::format("d1{}", autoFocus ? 1 : 0);
    if (command.starts_with("#APC") && command.size() == 12) {
      pan = std::stoi(command.substr(4, 4), nullptr, 16);
      tilt = std::stoi(command.substr(8, 4), nullptr, 16);
      return "aPC" + command.substr(4);
    }
    if (command.starts_with("#AXZ")) {
      zoom = std::stoi(command.substr(4), nullptr, 16);
      return "axz" + command.substr(4);
    }
    if (command.starts_with("#AXF")) {
      focus = std::stoi(command.substr(4), nullptr, 16);
      return "axf" + command.substr(4);
    }
    if (command.starts_with("#D1")) {
      autoFocus = command.substr(3) == "1";
      return "d1" + command.substr(3);
    }
    if (command.starts_with("#PTS"))
      return "pTS" + command.substr(4);
    return "ER1:" + command.substr(1);
  }

  std::vector<std::string> sent() {
    std::lock_guard lock(mutex);
    return commands;
  }
};

std::shared_ptr<PhPanasonicPtzResource> cameraAt(FakeHead &head,
                                                 int gapMs = 10) {
  auto camera = std::make_shared<PhPanasonicPtzResource>();
  camera->setHost("127.0.0.1");
  camera->setPort(head.server.port());
  camera->setCommandGap(gapMs);
  return camera;
}

float angleBetween(const PhQuaternionf &a, const PhQuaternionf &b) {
  return static_cast<float>(a.toEigen().angularDistance(b.toEigen()) / kRadian);
}

} // namespace

TEST(PhPanasonicPtz, SpellsTheCommands) {
  EXPECT_EQ(PhPanasonicPtz::path("APC80008000"),
            "/cgi-bin/aw_ptz?cmd=%23APC80008000&res=1");
  EXPECT_EQ(PhPanasonicPtz::position(0x2D08), "2D08");
  EXPECT_EQ(PhPanasonicPtz::ring(0xFFF), "FFF");
  EXPECT_EQ(PhPanasonicPtz::ring(0x100), "555") << "clamped to the range";
  EXPECT_EQ(PhPanasonicPtz::answer("aPC7FFF7FFF", "aPC"), "7FFF7FFF");
  EXPECT_EQ(PhPanasonicPtz::answer("\"lPI555FFF800\"\r\n", "lPI"), "555FFF800");
  EXPECT_FALSE(PhPanasonicPtz::answer("ER3:APC", "aPC"));
}

TEST(PhPanasonicPtzCamera, ReportsWhereTheHeadPoints) {
  FakeHead head;
  {
    std::lock_guard lock(head.mutex);
    // The ends the specification gives: pan +175 degrees is D2F5h, tilt +90
    // (up) is 5556h.
    head.pan = 0xD2F5;
    head.tilt = 0x5556;
    head.zoom = 0xFFF;
    head.focus = 0x555;
    head.iris = 0xAAA;
  }
  auto camera = cameraAt(head);
  camera->enable();
  auto pose = camera->find<PhPoseSensor>();
  auto lens = camera->find<PhLensEncoderSensor>();
  ASSERT_TRUE(waitFor([&] { return pose->frameCount() > 0; }))
      << camera->getStatus().message;
  EXPECT_LT(angleBetween(pose->latest()->rotation, phPtzRotation(175.0, 90.0)),
            0.02f);
  ASSERT_TRUE(waitFor([&] { return lens->frameCount() > 0; }));
  EXPECT_NEAR(lens->latest()->zoom, 1.0f, 1e-4f);
  EXPECT_NEAR(lens->latest()->focus, 0.0f, 1e-4f);
  EXPECT_NEAR(lens->latest()->iris, 0.5f, 1e-3f);
  EXPECT_TRUE(camera->isStreaming());
  camera->disable();
}

TEST(PhPanasonicPtzCamera, TheActuatorsMoveTheHead) {
  FakeHead head;
  auto camera = cameraAt(head);
  camera->enable();
  ASSERT_TRUE(
      waitFor([&] { return camera->find<PhPoseSensor>()->frameCount() > 0; }));
  camera->findActuator("Pan")->command(static_cast<float>(-90.0 * kRadian));
  camera->findActuator("Tilt")->command(static_cast<float>(30.0 * kRadian));
  EXPECT_TRUE(waitFor([&] {
    std::lock_guard lock(head.mutex);
    return std::abs(head.pan - (0x8000 - std::lround(90 * kUnits))) <= 1 &&
           std::abs(head.tilt - (0x8000 - std::lround(30 * kUnits))) <= 1;
  }));
  camera->findActuator("Zoom")->command(0.5f);
  camera->findActuator("Auto Focus")->command(1.0f);
  EXPECT_TRUE(waitFor([&] {
    std::lock_guard lock(head.mutex);
    return head.zoom == 0xAAA && head.autoFocus;
  }));
  // Half the fastest to the right and up: 25 steps past 50 each way.
  camera->findActuator("Pan Speed")
      ->command(static_cast<float>(30.0 * kRadian));
  camera->findActuator("Tilt Speed")
      ->command(static_cast<float>(30.0 * kRadian));
  EXPECT_TRUE(waitFor([&] {
    for (const auto &command : head.sent())
      if (command == "#PTS7575")
        return true;
    return false;
  }));
  // Not renewed: it stops.
  EXPECT_TRUE(waitFor([&] {
    const auto sent = head.sent();
    for (auto it = sent.rbegin(); it != sent.rend(); ++it)
      if (it->starts_with("#PTS"))
        return *it == "#PTS5050";
    return false;
  }));
  camera->disable();
}

TEST(PhPanasonicPtzCamera, KeepsTheGapBetweenCommands) {
  FakeHead head;
  auto camera = cameraAt(head, 130);
  camera->enable();
  ASSERT_TRUE(waitFor([&] {
    std::lock_guard lock(head.mutex);
    return head.times.size() >= 6;
  }));
  camera->disable();
  std::lock_guard lock(head.mutex);
  for (size_t i = 1; i < head.times.size(); ++i)
    EXPECT_GE(head.times[i] - head.times[i - 1], std::chrono::milliseconds(125))
        << "between " << head.commands[i - 1] << " and " << head.commands[i];
}

TEST(PhPanasonicPtzCamera, NoCameraSaysSo) {
  auto camera = std::make_shared<PhPanasonicPtzResource>();
  camera->setHost("127.0.0.1");
  // Nothing listens on port 1.
  camera->setPort(1);
  camera->enable();
  // Windows retries the connection a refused port answers for about 2 s.
  EXPECT_TRUE(waitFor(
      [&] {
        return camera->getStatus().message.find("no answer") !=
               std::string::npos;
      },
      10000))
      << camera->getStatus().message;
  EXPECT_FALSE(camera->isStreaming());
  camera->disable();
}
