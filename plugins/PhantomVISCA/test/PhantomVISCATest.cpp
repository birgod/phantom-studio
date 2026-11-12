#include "PhVisca.hpp"
#include "PhViscaCameraResource.hpp"
#include <PhActuator.hpp>
#include <PhSensors.hpp>
#include <PhSerialServer.hpp>
#include <PhSocketPoller.hpp>
#include <PhUdpSocket.hpp>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <mutex>
#include <numbers>
#include <thread>
#include <vector>
#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

// No camera is needed: a fake one answers as Sony's command lists say.
namespace {

constexpr double kRadian = std::numbers::pi / 180.0;

std::string bytes(std::initializer_list<int> list) {
  std::string out;
  for (const int b : list)
    out.push_back(static_cast<char>(b));
  return out;
}

template <typename Predicate> bool waitFor(Predicate done, int ms = 2000) {
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (!done()) {
    if (std::chrono::steady_clock::now() > until)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return true;
}

// A head's state and what it makes of a packet: the answers it gives, as the
// BRC-X400's list spells them.
struct Head {
  std::mutex mutex;
  int32_t pan = 0;
  int32_t tilt = 0;
  uint32_t zoom = 0;
  uint32_t focus = 0x1000;
  uint32_t iris = 0x19;
  bool autoFocus = true;
  std::vector<std::string> commands;

  static std::string answer(const std::string &data) {
    return bytes({0x90, 0x50}) + data + bytes({0xFF});
  }

  // The replies to one packet, in order.
  std::vector<std::string> handle(const std::string &packet) {
    std::lock_guard lock(mutex);
    const auto *b = reinterpret_cast<const uint8_t *>(packet.data());
    if (packet.size() >= 4 && b[1] == 0x09) {
      if (b[2] == 0x06 && b[3] == 0x12)
        return {answer(phViscaNibbles(static_cast<uint32_t>(pan), 4) +
                       phViscaNibbles(static_cast<uint32_t>(tilt), 4))};
      if (b[2] == 0x04 && b[3] == 0x47)
        return {answer(phViscaNibbles(zoom, 4))};
      if (b[2] == 0x04 && b[3] == 0x48)
        return {answer(phViscaNibbles(focus, 4))};
      if (b[2] == 0x04 && b[3] == 0x4B)
        return {answer(phViscaNibbles(iris, 4))};
      if (b[2] == 0x04 && b[3] == 0x38)
        return {answer(bytes({autoFocus ? 0x02 : 0x03}))};
      return {bytes({0x90, 0x60, 0x02, 0xFF})};
    }
    commands.push_back(packet);
    if (packet.size() == 15 && b[2] == 0x06 && b[3] == 0x02) {
      pan = phViscaSigned(phViscaFromNibbles(packet, 6, 4), 16);
      tilt = phViscaSigned(phViscaFromNibbles(packet, 10, 4), 16);
    } else if (packet.size() == 9 && b[2] == 0x04 && b[3] == 0x47) {
      zoom = phViscaFromNibbles(packet, 4, 4);
    } else if (packet.size() == 9 && b[2] == 0x04 && b[3] == 0x48) {
      focus = phViscaFromNibbles(packet, 4, 4);
    } else if (packet.size() == 6 && b[2] == 0x04 && b[3] == 0x38) {
      autoFocus = b[4] == 0x02;
    }
    return {bytes({0x90, 0x41, 0xFF}), bytes({0x90, 0x51, 0xFF})};
  }

  std::vector<std::string> sent() {
    std::lock_guard lock(mutex);
    return commands;
  }
};

// The head behind VISCA over IP, on the loopback.
struct NetworkHead {
  Head head;
  PhUdpSocket socket;
  uint16_t port = 0;
  std::atomic<bool> quiet{false};
  std::jthread thread;

  NetworkHead() {
    socket.bind(PhEndpoint(PhIpAddress::loopback(), 0));
    port = socket.localEndpoint().port();
    socket.setBlocking(false);
    thread = std::jthread([this](std::stop_token stop) { serve(stop); });
  }
  ~NetworkHead() {
    thread.request_stop();
    thread.join();
  }

  void reply(const PhEndpoint &to, uint16_t type, uint32_t sequence,
             const std::string &payload) {
    const std::string data = phViscaWrap({type, sequence, payload});
    socket.sendTo(data.data(), data.size(), to);
  }

  void serve(std::stop_token stop) {
    PhSocketPoller poller;
    poller.add(socket, PhSocketPoller::Read);
    std::vector<PhSocketPoller::Entry> ready;
    while (!stop.stop_requested()) {
      if (poller.poll(20, ready) <= 0)
        continue;
      char buffer[64];
      PhEndpoint from;
      const long got = socket.receiveFrom(buffer, sizeof(buffer), from);
      if (got <= 0 || quiet)
        continue;
      const auto message =
          phViscaUnwrap(std::string(buffer, static_cast<size_t>(got)));
      if (!message)
        continue;
      if (message->type == kPhViscaControl) {
        reply(from, kPhViscaControlReply, 0, bytes({0x01}));
        continue;
      }
      for (const auto &answer : head.handle(message->payload))
        reply(from, kPhViscaReply, message->sequence, answer);
    }
  }
};

std::shared_ptr<PhViscaCameraResource> cameraAt(const NetworkHead &head) {
  auto camera = std::make_shared<PhViscaCameraResource>();
  camera->setHost("127.0.0.1");
  camera->setPort(head.port);
  return camera;
}

float angleBetween(const PhQuaternionf &a, const PhQuaternionf &b) {
  return static_cast<float>(a.toEigen().angularDistance(b.toEigen()) /
                            kRadian);
}

} // namespace

// ── The protocol ───────────────────────────────────────────────────────────

TEST(PhVisca, WrapsAsTheListSays) {
  // A VISCA command 81 01 04 38 02 FF, sequence 1: payload type 01 00, length
  // 00 06, sequence 00 00 00 01.
  const std::string data =
      phViscaWrap({kPhViscaCommand, 1, bytes({0x81, 0x01, 0x04, 0x38, 0x02,
                                              0xFF})});
  EXPECT_EQ(data, bytes({0x01, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x01, 0x81,
                         0x01, 0x04, 0x38, 0x02, 0xFF}));
  const auto back = phViscaUnwrap(data);
  ASSERT_TRUE(back);
  EXPECT_EQ(back->type, kPhViscaCommand);
  EXPECT_EQ(back->sequence, 1u);
  EXPECT_EQ(back->payload.size(), 6u);
  EXPECT_FALSE(phViscaUnwrap(data.substr(0, 10)));
}

TEST(PhVisca, SpellsThePacketsAsTheListSays) {
  // Pan +170 degrees (2200h) and tilt -20 (FC00h) at the fastest.
  EXPECT_EQ(PhVisca::absolutePosition(1, 0x18, 0x17, 0x2200, -1024),
            bytes({0x81, 0x01, 0x06, 0x02, 0x18, 0x17, 0x02, 0x02, 0x00, 0x00,
                   0x0F, 0x0C, 0x00, 0x00, 0xFF}));
  EXPECT_EQ(PhVisca::drive(1, 5, 6, -1, 1),
            bytes({0x81, 0x01, 0x06, 0x01, 0x05, 0x06, 0x01, 0x01, 0xFF}));
  EXPECT_EQ(PhVisca::drive(1, 5, 6, 0, 0),
            bytes({0x81, 0x01, 0x06, 0x01, 0x05, 0x06, 0x03, 0x03, 0xFF}));
  EXPECT_EQ(PhVisca::zoomDirect(1, 0x4000),
            bytes({0x81, 0x01, 0x04, 0x47, 0x04, 0x00, 0x00, 0x00, 0xFF}));
  EXPECT_EQ(PhVisca::irisDirect(1, 0x19),
            bytes({0x81, 0x01, 0x04, 0x4B, 0x00, 0x00, 0x01, 0x09, 0xFF}));
  EXPECT_EQ(PhVisca::panTiltInquiry(1), bytes({0x81, 0x09, 0x06, 0x12, 0xFF}));
  // On a line, camera 3.
  EXPECT_EQ(PhVisca::focusModeInquiry(3),
            bytes({0x83, 0x09, 0x04, 0x38, 0xFF}));
}

TEST(PhVisca, ReadsTheReplies) {
  EXPECT_EQ(phViscaReadReply(bytes({0x90, 0x41, 0xFF})).kind,
            PhViscaReply::Kind::Ack);
  EXPECT_EQ(phViscaReadReply(bytes({0x90, 0x52, 0xFF})).kind,
            PhViscaReply::Kind::Completion);
  const auto answer = phViscaReadReply(bytes({0x90, 0x50, 0x02, 0xFF}));
  EXPECT_EQ(answer.kind, PhViscaReply::Kind::Answer);
  EXPECT_EQ(answer.data, bytes({0x02}));
  const auto error = phViscaReadReply(bytes({0x90, 0x60, 0x41, 0xFF}));
  EXPECT_EQ(error.kind, PhViscaReply::Kind::Error);
  EXPECT_EQ(phViscaErrorText(error.error), "command not executable");
  EXPECT_EQ(phViscaReadReply(bytes({0x12, 0x34})).kind,
            PhViscaReply::Kind::Unknown);
}

TEST(PhVisca, NibblesCarrySignedPositions) {
  EXPECT_EQ(phViscaNibbles(0xDE00, 4), bytes({0x0D, 0x0E, 0x00, 0x00}));
  // -170 degrees is DE00h.
  EXPECT_EQ(phViscaSigned(phViscaFromNibbles(bytes({0x0D, 0x0E, 0x00, 0x00}),
                                             0, 4),
                          16),
            -8704);
  EXPECT_EQ(phViscaSigned(0x1200, 16), 4608);
}

// ── A camera over IP ───────────────────────────────────────────────────────

TEST(PhViscaCamera, ReportsWhereTheHeadPoints) {
  NetworkHead head;
  {
    std::lock_guard lock(head.head.mutex);
    head.head.pan = 2304;  // +45 degrees
    head.head.tilt = -512; // -10
    head.head.zoom = 0x2000;
    head.head.focus = 0xF000;
  }
  auto camera = cameraAt(head);
  camera->enable();
  auto pose = camera->find<PhPoseSensor>();
  auto lens = camera->find<PhLensEncoderSensor>();
  ASSERT_TRUE(waitFor([&] { return pose->frameCount() > 0; }))
      << camera->getStatus();
  EXPECT_LT(angleBetween(pose->latest()->rotation, phPtzRotation(45.0, -10.0)),
            1e-3f);
  ASSERT_TRUE(waitFor([&] { return lens->frameCount() > 0; }));
  EXPECT_NEAR(lens->latest()->zoom, 0.5f, 1e-4f);
  EXPECT_NEAR(lens->latest()->focus, 0.0f, 1e-4f) << "F000h is near";
  EXPECT_TRUE(lens->latest()->hasIris);
  EXPECT_NEAR(lens->latest()->iris, 1.0f, 1e-4f);
  EXPECT_TRUE(waitFor([&] { return camera->isStreaming(); }));
  EXPECT_TRUE(waitFor([&] {
    return camera->getStatus().find("answers at") != std::string::npos;
  })) << camera->getStatus();
  camera->disable();
}

TEST(PhViscaCamera, TheActuatorsMoveTheHead) {
  NetworkHead head;
  auto camera = cameraAt(head);
  camera->enable();
  auto pose = camera->find<PhPoseSensor>();
  ASSERT_TRUE(waitFor([&] { return pose->frameCount() > 0; }));

  camera->findActuator("Pan")->command(static_cast<float>(30.0 * kRadian));
  camera->findActuator("Tilt")->command(static_cast<float>(-5.0 * kRadian));
  ASSERT_TRUE(waitFor([&] {
    std::lock_guard lock(head.head.mutex);
    return head.head.pan == 1536 && head.head.tilt == -256;
  }));
  EXPECT_TRUE(waitFor([&] {
    return angleBetween(pose->latest()->rotation, phPtzRotation(30.0, -5.0)) <
           1e-3f;
  }));
  EXPECT_TRUE(waitFor([&] {
    return std::abs(camera->findActuator("Pan")->feedback() -
                    static_cast<float>(30.0 * kRadian)) < 1e-4f;
  }));

  camera->findActuator("Zoom")->command(0.25f);
  camera->findActuator("Focus")->command(1.0f);
  EXPECT_TRUE(waitFor([&] {
    std::lock_guard lock(head.head.mutex);
    return head.head.zoom == 0x1000 && head.head.focus == 0x1000;
  }));
  camera->findActuator("Auto Focus")->command(0.0f);
  EXPECT_TRUE(waitFor([&] {
    std::lock_guard lock(head.head.mutex);
    return !head.head.autoFocus;
  }));
  camera->disable();
}

TEST(PhViscaCamera, ASpeedThatIsNotRenewedStops) {
  NetworkHead head;
  auto camera = cameraAt(head);
  camera->enable();
  ASSERT_TRUE(waitFor(
      [&] { return camera->find<PhPoseSensor>()->frameCount() > 0; }));
  // 45 degrees a second to the left: step 0Dh (47).
  camera->findActuator("Pan Speed")->command(static_cast<float>(-45.0 * kRadian));
  const std::string left =
      bytes({0x81, 0x01, 0x06, 0x01, 0x0D, 0x01, 0x01, 0x03, 0xFF});
  const std::string stop =
      bytes({0x81, 0x01, 0x06, 0x01, 0x01, 0x01, 0x03, 0x03, 0xFF});
  ASSERT_TRUE(waitFor([&] {
    for (const auto &sent : head.head.sent())
      if (sent == left)
        return true;
    return false;
  }));
  // Nobody says it again: within a second the head is stopped.
  EXPECT_TRUE(waitFor(
      [&] {
        const auto sent = head.head.sent();
        return !sent.empty() && sent.back() == stop;
      },
      1500));
  camera->disable();
}

TEST(PhViscaCamera, AHeadThatDoesNotAnswerSaysSo) {
  NetworkHead head;
  head.quiet = true;
  auto camera = cameraAt(head);
  camera->enable();
  EXPECT_TRUE(waitFor([&] {
    return camera->getStatus().find("no answer") != std::string::npos;
  })) << camera->getStatus();
  EXPECT_FALSE(camera->isStreaming());
  // And comes back when it does.
  head.quiet = false;
  EXPECT_TRUE(waitFor([&] { return camera->isStreaming(); }, 4000))
      << camera->getStatus();
  camera->disable();
}

// ── A camera on a serial line ──────────────────────────────────────────────

#ifndef _WIN32
TEST(PhViscaCamera, SpeaksBareVISCAOnASerialLine) {
  const int master = posix_openpt(O_RDWR | O_NOCTTY);
  ASSERT_GE(master, 0);
  ASSERT_EQ(grantpt(master), 0);
  ASSERT_EQ(unlockpt(master), 0);
  const std::string path = ptsname(master);

  Head head;
  {
    std::lock_guard lock(head.mutex);
    head.pan = -2560; // -50 degrees
    head.tilt = 1024; // +20
  }
  // The line's other end: packets end in FF, the camera at address 2 answers
  // as y = 2 + 8 would.
  std::jthread line([&](std::stop_token stop) {
    std::string pending;
    while (!stop.stop_requested()) {
      pollfd pfd{master, POLLIN, 0};
      if (::poll(&pfd, 1, 20) <= 0)
        continue;
      char buffer[64];
      const auto n = ::read(master, buffer, sizeof(buffer));
      if (n <= 0)
        continue;
      pending.append(buffer, static_cast<size_t>(n));
      for (size_t end; (end = pending.find('\xFF')) != std::string::npos;) {
        const std::string packet = pending.substr(0, end + 1);
        pending.erase(0, end + 1);
        if (static_cast<uint8_t>(packet[0]) != 0x82)
          continue;
        for (std::string answer : head.handle(packet)) {
          answer[0] = static_cast<char>(0xA0);
          [[maybe_unused]] const auto w =
              ::write(master, answer.data(), answer.size());
        }
      }
    }
  });

  PhSerialServer serial;
  ASSERT_TRUE(serial.initialize());
  auto camera = std::make_shared<PhViscaCameraResource>();
  camera->setSerialServer(&serial);
  camera->setTransport(PhViscaTransport::Serial);
  camera->setSerialPort(path);
  camera->setAddress(2);
  camera->enable();
  auto pose = camera->find<PhPoseSensor>();
  ASSERT_TRUE(waitFor([&] { return pose->frameCount() > 0; }))
      << camera->getStatus();
  EXPECT_LT(angleBetween(pose->latest()->rotation, phPtzRotation(-50.0, 20.0)),
            1e-3f);
  camera->findActuator("Zoom")->command(1.0f);
  EXPECT_TRUE(waitFor([&] {
    std::lock_guard lock(head.mutex);
    return head.zoom == 0x4000;
  }));
  camera->disable();
  serial.finalize();
  line.request_stop();
  line.join();
  ::close(master);
}
#endif
