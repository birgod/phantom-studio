#include <network/PhNetworkServer.hpp>
#include <network/PhUdpSocket.hpp>
#include <resource/calibration/PhLensResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhTrackedLensComponent3d.hpp>
#include <scene/3d/components/PhTrackedPoseComponent3d.hpp>
#include <serial/PhSerialServer.hpp>
#include "PhFreeD.hpp"
#include "PhFreeDReceiverResource.hpp"
#include "PhFreeDSenderComponent3d.hpp"

#include <chrono>
#include <cmath>

#include <gtest/gtest.h>
#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif
#include <memory>
#include <numbers>
#include <random>
#include <thread>

// No tracker is needed: the messages here are made to the letter of the
// operators guide and sent over the loopback.
namespace {

constexpr double kRadian = std::numbers::pi / 180.0;

// A message spelled out in bytes, its checksum worked out from the guide's
// rule.
std::string spelled(std::initializer_list<int> bytes) {
  std::string out;
  int sum = 0x40;
  for (const int byte : bytes) {
    out.push_back(static_cast<char>(byte));
    sum -= byte;
  }
  out.push_back(static_cast<char>(sum & 0xFF));
  return out;
}

uint16_t freePort() {
  PhUdpSocket probe;
  probe.bind(PhEndpoint(PhIpAddress::loopback(), 0));
  return probe.localEndpoint().port();
}

// A device opens on its own thread: until then it hears nothing.
bool listening(const PhFreeDReceiverResource &receiver) {
  for (int i = 0; i < 400; ++i) {
    if (receiver.getStatus().message.find("waiting to hear") !=
        std::string::npos)
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

struct Loopback {
  PhNetworkServer server;
  std::shared_ptr<PhFreeDReceiverResource> receiver =
      std::make_shared<PhFreeDReceiverResource>();
  PhUdpSocket sender;
  uint16_t port = 0;

  Loopback() {
    EXPECT_TRUE(server.initialize());
    port = freePort();
    receiver->setNetworkServer(&server);
    receiver->setPort(port);
    receiver->enable();
    EXPECT_TRUE(listening(*receiver)) << receiver->getStatus().message;
    sender.open();
  }
  ~Loopback() {
    receiver->disable();
    server.finalize();
  }
  void send(const std::string &data) {
    sender.sendTo(data.data(), data.size(),
                  PhEndpoint(PhIpAddress::loopback(), port));
  }
  // Sends until the sensor has what was sent.
  void sendUntilHeard(const PhFreeDPacket &packet) {
    const std::string data = phFreeDEncode(packet);
    auto pose = receiver->find<PhPoseSensor>();
    const uint64_t before = pose->frameCount();
    for (int i = 0; i < 200 && pose->frameCount() == before; ++i) {
      send(data);
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ASSERT_GT(pose->frameCount(), before);
    // One more round trip, so nothing sent above is still on its way.
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
};

// In the studio's axes as the guide defines them.
struct Studio {
  double x, y, z;
};

PhVector3f inScene(const Studio &s) {
  return PhVector3f(static_cast<float>(s.x), static_cast<float>(s.z),
                    static_cast<float>(s.y));
}

} // namespace

// ── The message ────────────────────────────────────────────────────────────

TEST(PhFreeD, ReadsTheGuidesOwnExampleValues) {
  // The guide gives the ends of each range in hex: +90 degrees is 2D0000, -180
  // is A60000, -131072 mm is 800000.
  const auto packets = phFreeDDecode(spelled({
      0xD1, 0x07,       // message, camera
      0x2D, 0x00, 0x00, // pan
      0xD3, 0x00, 0x00, // tilt
      0xA6, 0x00, 0x00, // roll
      0x80, 0x00, 0x00, // x
      0x00, 0x00, 0x40, // y: 1 mm
      0x00, 0x00, 0x20, // height: half a mm
      0x12, 0x34, 0x56, // zoom
      0xFE, 0xDC, 0xBA, // focus
      0xAB, 0xCD,       // spare
  }));
  ASSERT_EQ(packets.size(), 1u);
  const PhFreeDPacket &p = packets[0];
  EXPECT_EQ(p.camera, 7);
  EXPECT_DOUBLE_EQ(p.pan, 90.0);
  EXPECT_DOUBLE_EQ(p.tilt, -90.0);
  EXPECT_DOUBLE_EQ(p.roll, -180.0);
  EXPECT_DOUBLE_EQ(p.x, -131072.0);
  EXPECT_DOUBLE_EQ(p.y, 1.0);
  EXPECT_DOUBLE_EQ(p.height, 0.5);
  EXPECT_EQ(p.zoom, 0x123456u);
  EXPECT_EQ(p.focus, 0xFEDCBAu);
  EXPECT_EQ(p.spare, 0xABCD);
}

TEST(PhFreeD, WritesWhatItReads) {
  PhFreeDPacket p;
  p.camera = 3;
  p.pan = -123.456;
  p.tilt = 12.5;
  p.roll = 0.03125;
  p.x = 1234.5;
  p.y = -9876.25;
  p.height = 1500.0;
  p.zoom = 0xFFFFFF;
  p.focus = 1;
  p.spare = 0x8001;
  const std::string data = phFreeDEncode(p);
  EXPECT_EQ(data.size(), kPhFreeDPacketSize);
  const auto back = phFreeDDecode(data);
  ASSERT_EQ(back.size(), 1u);
  EXPECT_NEAR(back[0].pan, p.pan, 1.0 / 32768.0);
  EXPECT_NEAR(back[0].tilt, p.tilt, 1.0 / 32768.0);
  EXPECT_NEAR(back[0].roll, p.roll, 1.0 / 32768.0);
  EXPECT_NEAR(back[0].x, p.x, 1.0 / 64.0);
  EXPECT_NEAR(back[0].y, p.y, 1.0 / 64.0);
  EXPECT_NEAR(back[0].height, p.height, 1.0 / 64.0);
  EXPECT_EQ(back[0].zoom, p.zoom);
  EXPECT_EQ(back[0].focus, p.focus);
  EXPECT_EQ(back[0].spare, p.spare);
}

TEST(PhFreeD, FindsMessagesInAStreamAndRefusesDamagedOnes) {
  PhFreeDPacket a;
  a.camera = 1;
  PhFreeDPacket b;
  b.camera = 2;
  std::string damaged = phFreeDEncode(b);
  damaged[5] = static_cast<char>(damaged[5] ^ 0x01);

  int rejected = 0;
  // Noise, one good, one damaged, one good, and half a message.
  const std::string stream = std::string("\x00\x12\x34", 3) + phFreeDEncode(a) +
                             damaged + phFreeDEncode(b) +
                             phFreeDEncode(a).substr(0, 10);
  const auto packets = phFreeDDecode(stream, &rejected);
  ASSERT_EQ(packets.size(), 2u);
  EXPECT_EQ(packets[0].camera, 1);
  EXPECT_EQ(packets[1].camera, 2);
  EXPECT_EQ(rejected, 1);
  EXPECT_TRUE(phFreeDDecode("").empty());
}

// ── Into the scene's axes ──────────────────────────────────────────────────

TEST(PhFreeD, ThePositionSwapsYAndHeightIntoMetres) {
  PhFreeDPacket p;
  p.x = 1000.0;
  p.y = 2000.0;
  p.height = 3000.0;
  EXPECT_EQ(phFreeDPosition(p), PhVector3f(1.0f, 3.0f, 2.0f));
}

TEST(PhFreeD, AnglesLookWhereTheGuideSays) {
  const auto look = [](double pan, double tilt, double roll) {
    PhFreeDPacket p;
    p.pan = pan;
    p.tilt = tilt;
    p.roll = roll;
    return phFreeDRotation(p).toEigen();
  };
  const Eigen::Vector3f forward = Eigen::Vector3f::UnitZ();
  const Eigen::Vector3f up = Eigen::Vector3f::UnitY();
  const Eigen::Vector3f right = Eigen::Vector3f::UnitX();

  // At rest it looks down the studio's +Y, the scene's +z.
  EXPECT_LT((look(0, 0, 0) * forward - forward).norm(), 1e-5f);
  // A pan is to the right: +X, the scene's +x.
  EXPECT_LT((look(90, 0, 0) * forward - right).norm(), 1e-5f);
  // A tilt is upwards.
  EXPECT_LT((look(0, 90, 0) * forward - up).norm(), 1e-5f);
  // A roll is clockwise from behind: up leans to the right.
  EXPECT_LT((look(0, 0, 90) * up - right).norm(), 1e-5f);
  // Roll does not move where it looks; pan does not move what is up with no
  // tilt on.
  EXPECT_LT((look(0, 0, 37) * forward - forward).norm(), 1e-5f);
  EXPECT_LT((look(61, 0, 0) * up - up).norm(), 1e-5f);
}

TEST(PhFreeD, AllThreeTogetherPutTheOpticalAxisWhereItBelongs) {
  // The optical axis and the sideways of the picture, worked out from the
  // guide's definitions in its own axes rather than through any rotation.
  for (const auto &[pan, tilt, roll] :
       {std::tuple{30.0, 20.0, 10.0}, std::tuple{-150.0, -35.0, 25.0},
        std::tuple{179.0, 60.0, -80.0}}) {
    const double cp = std::cos(pan * kRadian), sp = std::sin(pan * kRadian);
    const double ct = std::cos(tilt * kRadian), st = std::sin(tilt * kRadian);
    const double cr = std::cos(roll * kRadian), sr = std::sin(roll * kRadian);
    const Studio axis{sp * ct, cp * ct, st};
    const Studio side{cp, -sp, 0.0};
    const Studio top{-sp * st, -cp * st, ct};
    const Studio rolled{side.x * cr - top.x * sr, side.y * cr - top.y * sr,
                        side.z * cr - top.z * sr};
    PhFreeDPacket p;
    p.pan = pan;
    p.tilt = tilt;
    p.roll = roll;
    const Eigen::Quaternionf r = phFreeDRotation(p).toEigen();
    EXPECT_LT((r * Eigen::Vector3f::UnitZ() - inScene(axis).toEigen()).norm(),
              1e-5f);
    EXPECT_LT((r * Eigen::Vector3f::UnitX() - inScene(rolled).toEigen()).norm(),
              1e-5f);
  }
}

// ── Over the wire ──────────────────────────────────────────────────────────

TEST(PhFreeDReceiver, PublishesThePoseAndTheLensAndSaysSo) {
  Loopback link;
  EXPECT_NE(link.receiver->getStatus().message.find("waiting to hear"),
            std::string::npos);
  link.receiver->setZoomWide(1000);
  link.receiver->setZoomTele(3000);
  // A focus ring running the other way.
  link.receiver->setFocusNear(5000);
  link.receiver->setFocusFar(1000);

  PhFreeDPacket p;
  p.camera = 4;
  p.pan = 45.0;
  p.x = 500.0;
  p.y = 1000.0;
  p.height = 1500.0;
  p.zoom = 1500;
  p.focus = 4000;
  link.sendUntilHeard(p);

  const auto pose = link.receiver->find<PhPoseSensor>()->latest();
  EXPECT_EQ(pose->position, PhVector3f(0.5f, 1.5f, 1.0f));
  const auto lens = link.receiver->find<PhLensEncoderSensor>()->latest();
  EXPECT_NEAR(lens->zoom, 0.25f, 1e-6f);
  EXPECT_NEAR(lens->focus, 0.25f, 1e-6f);
  EXPECT_FALSE(lens->hasIris);
  EXPECT_EQ(link.receiver->getRawZoom(), 1500);
  EXPECT_EQ(link.receiver->getRawFocus(), 4000);

  for (int i = 0; i < 100 && !link.receiver->isStreaming(); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_TRUE(link.receiver->isStreaming());
  for (int i = 0; i < 100 && link.receiver->getStatus().message.find(
                                 "Receiving camera 4") == std::string::npos;
       ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_NE(link.receiver->getStatus().message.find("Receiving camera 4"),
            std::string::npos)
      << link.receiver->getStatus().message;
}

TEST(PhFreeDReceiver, RingsPastTheirEndsStopThere) {
  Loopback link;
  link.receiver->setZoomWide(1000);
  link.receiver->setZoomTele(2000);
  PhFreeDPacket p;
  p.zoom = 9000;
  link.sendUntilHeard(p);
  EXPECT_EQ(link.receiver->find<PhLensEncoderSensor>()->latest()->zoom, 1.0f);
}

TEST(PhFreeDReceiver, TheIrisIsInTheSpareFieldOnlyWhenSaid) {
  Loopback link;
  PhFreeDPacket p;
  p.spare = 0x8000;
  link.sendUntilHeard(p);
  EXPECT_FALSE(link.receiver->find<PhLensEncoderSensor>()->latest()->hasIris);
  link.receiver->setIrisInSpare(true);
  link.receiver->setIrisOpen(0);
  link.receiver->setIrisClosed(0x10000 - 1);
  link.sendUntilHeard(p);
  const auto lens = link.receiver->find<PhLensEncoderSensor>()->latest();
  EXPECT_TRUE(lens->hasIris);
  EXPECT_NEAR(lens->iris, 0.5f, 1e-3f);
}

TEST(PhFreeDReceiver, TheEndsOfARingCanBeMarkedFromWhereItIs) {
  Loopback link;
  PhFreeDPacket p;
  p.zoom = 1234;
  p.focus = 4321;
  link.sendUntilHeard(p);
  link.receiver->markZoomWide();
  link.receiver->markFocusNear();
  p.zoom = 2234;
  p.focus = 321;
  link.sendUntilHeard(p);
  link.receiver->markZoomTele();
  link.receiver->markFocusFar();
  EXPECT_EQ(link.receiver->getZoomWide(), 1234);
  EXPECT_EQ(link.receiver->getZoomTele(), 2234);
  EXPECT_EQ(link.receiver->getFocusNear(), 4321);
  EXPECT_EQ(link.receiver->getFocusFar(), 321);

  p.zoom = 1734;
  p.focus = 2321;
  link.sendUntilHeard(p);
  const auto lens = link.receiver->find<PhLensEncoderSensor>()->latest();
  EXPECT_NEAR(lens->zoom, 0.5f, 1e-5f);
  EXPECT_NEAR(lens->focus, 0.5f, 1e-5f);
}

TEST(PhFreeDReceiver, FollowsOneCameraOfSeveralOnAPort) {
  Loopback link;
  PhFreeDPacket one;
  one.camera = 1;
  one.x = 1000.0;
  PhFreeDPacket two;
  two.camera = 2;
  two.x = 2000.0;

  // Any: the first heard, not jumping between them.
  link.sendUntilHeard(one);
  link.send(phFreeDEncode(two));
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_FLOAT_EQ(link.receiver->find<PhPoseSensor>()->latest()->position.x(),
                  1.0f);
  for (int i = 0; i < 100 && link.receiver->getStatus().message.find(
                                 "Also heard 2") == std::string::npos;
       ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_NE(link.receiver->getStatus().message.find("Also heard 2"),
            std::string::npos)
      << link.receiver->getStatus().message;

  // Named: that one.
  link.receiver->setCameraId(2);
  link.sendUntilHeard(two);
  EXPECT_FLOAT_EQ(link.receiver->find<PhPoseSensor>()->latest()->position.x(),
                  2.0f);
  const uint64_t count = link.receiver->find<PhPoseSensor>()->frameCount();
  link.send(phFreeDEncode(one));
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(link.receiver->find<PhPoseSensor>()->frameCount(), count);
}

TEST(PhFreeDReceiver, ADamagedMessageMovesNothingAndIsCounted) {
  Loopback link;
  PhFreeDPacket p;
  p.x = 1000.0;
  link.sendUntilHeard(p);
  auto pose = link.receiver->find<PhPoseSensor>();
  const uint64_t count = pose->frameCount();
  std::string damaged = phFreeDEncode(p);
  damaged[12] = static_cast<char>(damaged[12] ^ 0x40);
  link.send(damaged);
  for (int i = 0; i < 100 && link.receiver->getStatus().message.find(
                                 "failed the checksum") == std::string::npos;
       ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_EQ(pose->frameCount(), count);
  EXPECT_NE(link.receiver->getStatus().message.find("failed the checksum"),
            std::string::npos)
      << link.receiver->getStatus().message;
}

// ── All the way to a camera in a scene ─────────────────────────────────────

TEST(PhFreeDReceiver, ACameraInASceneLooksWhereTheTrackerSays) {
  Loopback link;
  auto lens = std::make_shared<PhLensResource>();
  constexpr float kFov = std::numbers::pi_v<float> / 180.0f;
  const auto wide = PhCameraIntrinsics::fromFovY(1920, 1080, 60.0f * kFov);
  const auto tele = PhCameraIntrinsics::fromFovY(1920, 1080, 10.0f * kFov);
  ASSERT_TRUE(lens->addMeasurement(0.0f, 0.0f, wide));
  ASSERT_TRUE(lens->addMeasurement(1.0f, 0.0f, tele));

  PhNode3d world{"World"};
  PhNode3d *node = world.createChild("Camera");
  auto cameraComponent = std::make_shared<PhCameraComponent3d>();
  PhCameraComponent3d *camera = cameraComponent.get();
  node->addComponent(cameraComponent);
  camera->setLens(PhRef<PhLensResource>(lens));
  auto poseComponent = std::make_shared<PhTrackedPoseComponent3d>();
  PhTrackedPoseComponent3d *pose = poseComponent.get();
  node->addComponent(poseComponent);
  pose->setDevice(PhRef<PhSensorSourceResource>(link.receiver));
  auto lensComponent = std::make_shared<PhTrackedLensComponent3d>();
  PhTrackedLensComponent3d *rings = lensComponent.get();
  node->addComponent(lensComponent);
  rings->setDevice(PhRef<PhSensorSourceResource>(link.receiver));
  world.sceneLoad();

  PhFreeDPacket p;
  p.pan = 30.0;
  p.tilt = 20.0;
  p.roll = 10.0;
  p.x = 1000.0;
  p.y = -3000.0;
  p.height = 1500.0;
  p.zoom = 0xFFFFFF; // the long end, with the receiver's ends as they stand
  link.sendUntilHeard(p);
  pose->sceneUpdateContent();
  rings->sceneUpdateContent();

  EXPECT_NEAR(camera->getIntrinsics().fy, tele.fy, 1.0f);

  // A point on the optical axis, worked out from the guide's definitions, lands
  // in the middle of the picture; one to the picture's right, on the same scan
  // line, to the right of the middle and level with it.
  const double cp = std::cos(p.pan * kRadian), sp = std::sin(p.pan * kRadian);
  const double ct = std::cos(p.tilt * kRadian), st = std::sin(p.tilt * kRadian);
  const double cr = std::cos(p.roll * kRadian), sr = std::sin(p.roll * kRadian);
  const Studio axis{sp * ct, cp * ct, st};
  const Studio side{cp, -sp, 0.0};
  const Studio top{-sp * st, -cp * st, ct};
  const Studio right{side.x * cr - top.x * sr, side.y * cr - top.y * sr,
                     side.z * cr - top.z * sr};
  const Studio eye{1.0, -3.0, 1.5};
  const auto ndc = [&](double along, double across) {
    const PhVector3f point =
        inScene({eye.x + axis.x * along + right.x * across,
                 eye.y + axis.y * along + right.y * across,
                 eye.z + axis.z * along + right.z * across});
    const Eigen::Vector4f clip =
        camera->getViewProjectionMatrix(16.0f / 9.0f).toEigen() *
        Eigen::Vector4f(point.x(), point.y(), point.z(), 1.0f);
    return Eigen::Vector2f(clip.x() / clip.w(), clip.y() / clip.w());
  };
  const Eigen::Vector2f centre = ndc(10.0, 0.0);
  EXPECT_NEAR(centre.x(), 0.0f, 1e-3f);
  EXPECT_NEAR(centre.y(), 0.0f, 1e-3f);
  const Eigen::Vector2f aside = ndc(10.0, 0.5);
  EXPECT_GT(aside.x(), 0.1f);
  EXPECT_NEAR(aside.y(), 0.0f, 1e-3f);
  world.sceneUnload();
}

// ── A serial line ──────────────────────────────────────────────────────────

TEST(PhFreeD, AStreamCutAnywhereGivesEveryMessage) {
  std::string stream;
  for (int i = 0; i < 6; ++i) {
    PhFreeDPacket p;
    p.camera = static_cast<uint8_t>(i);
    p.pan = 10.0 * i;
    stream += phFreeDEncode(p);
  }
  // Joining the line in the middle of a message, then a byte at a time, then
  // in pieces that cut messages anywhere.
  for (const size_t piece : {size_t(1), size_t(7), size_t(30), size_t(64)}) {
    PhFreeDStream line;
    std::vector<PhFreeDPacket> got;
    for (size_t at = 11; at < stream.size(); at += piece) {
      const auto some = line.feed(stream.substr(at, piece));
      got.insert(got.end(), some.begin(), some.end());
    }
    ASSERT_EQ(got.size(), 5u) << piece;
    for (size_t i = 0; i < got.size(); ++i)
      EXPECT_EQ(got[i].camera, i + 1);
    // Starting in the middle of one is not a damaged message.
    EXPECT_EQ(line.rejected(), 0) << piece;
  }
}

TEST(PhFreeD, AStreamCountsADamagedMessageOnceInStep) {
  PhFreeDPacket p;
  std::string damaged = phFreeDEncode(p);
  damaged[9] = static_cast<char>(damaged[9] ^ 0x10);
  PhFreeDStream line;
  const auto got = line.feed(phFreeDEncode(p) + damaged + phFreeDEncode(p));
  EXPECT_EQ(got.size(), 2u);
  EXPECT_EQ(line.rejected(), 1);
}

#ifndef _WIN32
namespace {

// The far end of a serial line: a pseudo-terminal, whose other end the serial
// server opens as it would a real port.
struct SerialEnd {
  int master = -1;
  std::string path;
  SerialEnd() {
    master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0)
      if (const char *name = ptsname(master))
        path = name;
  }
  ~SerialEnd() {
    if (master >= 0)
      ::close(master);
  }
  void write(const std::string &bytes) {
    [[maybe_unused]] const auto n = ::write(master, bytes.data(), bytes.size());
  }
  // What has come down the line within `ms`.
  std::string read(int ms) {
    std::string got;
    const auto until =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < until) {
      pollfd pfd{master, POLLIN, 0};
      if (::poll(&pfd, 1, 10) > 0) {
        char buffer[256];
        const auto n = ::read(master, buffer, sizeof(buffer));
        if (n > 0)
          got.append(buffer, static_cast<size_t>(n));
      }
    }
    return got;
  }
};

} // namespace

TEST(PhFreeDReceiver, ReadsAHeadOnASerialLine) {
  SerialEnd line;
  ASSERT_FALSE(line.path.empty());
  PhSerialServer serial;
  ASSERT_TRUE(serial.initialize());
  auto receiver = std::make_shared<PhFreeDReceiverResource>();
  receiver->setSerialServer(&serial);
  receiver->setTransport(PhFreeDTransport::Serial);
  receiver->setSerialPort(line.path);
  receiver->enable();
  ASSERT_TRUE(listening(*receiver)) << receiver->getStatus().message;
  EXPECT_NE(receiver->getStatus().message.find("serial port " + line.path),
            std::string::npos)
      << receiver->getStatus().message;

  PhFreeDPacket p;
  p.camera = 2;
  p.pan = 45.0;
  p.x = 500.0;
  p.y = 1000.0;
  p.height = 1500.0;
  // As a line delivers it: half a message, then the rest with more.
  const std::string message = phFreeDEncode(p);
  auto pose = receiver->find<PhPoseSensor>();
  line.write(message.substr(5));
  line.write(message.substr(0, 13));
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  line.write(message.substr(13) + message);
  for (int i = 0; i < 200 && pose->frameCount() < 2; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  ASSERT_EQ(pose->frameCount(), 2u);
  EXPECT_EQ(pose->latest()->position, PhVector3f(0.5f, 1.5f, 1.0f));

  receiver->disable();
  serial.finalize();
}
#endif

// ── Out of a scene ─────────────────────────────────────────────────────────

TEST(PhFreeD, AScenePoseGoesOutAsItComesIn) {
  std::mt19937 random(7);
  std::uniform_real_distribution<float> angle(-1.4f, 1.4f);
  std::uniform_real_distribution<float> place(-20.0f, 20.0f);
  for (int i = 0; i < 200; ++i) {
    const PhVector3f position(place(random), place(random), place(random));
    const PhQuaternionf rotation = PhQuaternionf::fromEulerYXZ(
        PhVector3f(angle(random), 2.0f * angle(random), angle(random)));
    PhFreeDPacket p;
    phFreeDSetPose(p, position, rotation);
    // Through the message's own units.
    const auto back = phFreeDDecode(phFreeDEncode(p));
    ASSERT_EQ(back.size(), 1u);
    EXPECT_LT((phFreeDPosition(back[0]) - position).norm(), 1e-4f);
    EXPECT_GT(std::abs(phFreeDRotation(back[0]).dot(rotation)), 1.0f - 1e-6f);
  }
}

TEST(PhFreeD, APanGoesOnPastTheBack) {
  PhFreeDPacket p;
  const auto at = [](double degrees) {
    return PhQuaternionf::fromEulerYXZ(
        PhVector3f(0.0f, static_cast<float>(degrees * kRadian), 0.0f));
  };
  phFreeDSetPose(p, PhVector3f::Zero(), at(-179.0), 179.0);
  EXPECT_NEAR(p.pan, 181.0, 1e-3);
  phFreeDSetPose(p, PhVector3f::Zero(), at(-100.0), 250.0);
  // Past what the field holds: back round.
  EXPECT_NEAR(p.pan, -100.0, 1e-3);
  phFreeDSetPose(p, PhVector3f::Zero(), at(170.0), 0.0);
  EXPECT_NEAR(p.pan, 170.0, 1e-3);
}

namespace {

// A scene camera sending to a receiver on the loopback.
struct SentCamera {
  Loopback link;
  PhNode3d world{"World"};
  PhNode3d *node = nullptr;
  PhCameraComponent3d *camera = nullptr;
  PhFreeDSenderComponent3d *sender = nullptr;

  SentCamera() {
    node = world.createChild("Camera");
    auto cameraComponent = std::make_shared<PhCameraComponent3d>();
    camera = cameraComponent.get();
    node->addComponent(cameraComponent);
    auto senderComponent = std::make_shared<PhFreeDSenderComponent3d>();
    sender = senderComponent.get();
    node->addComponent(senderComponent);
    sender->setHost("127.0.0.1");
    sender->setPort(link.port);
    sender->setCameraId(9);
    world.sceneLoad();
  }
  ~SentCamera() { world.sceneUnload(); }

  // Steps until the receiver has heard a new message.
  void step() {
    auto pose = link.receiver->find<PhPoseSensor>();
    const uint64_t before = pose->frameCount();
    for (int i = 0; i < 200 && pose->frameCount() == before; ++i) {
      sender->lateUpdateContent();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ASSERT_GT(pose->frameCount(), before);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
};

} // namespace

TEST(PhFreeDSender, AReceiverReadsBackTheCameraItSent) {
  SentCamera scene;
  scene.node->transform().setPosition(PhVector3f(1.5f, 2.0f, -4.0f));
  scene.node->transform().setRotation(
      PhQuaternionf::fromEulerYXZ(PhVector3f(0.3f, 2.5f, -0.2f)));
  scene.camera->setZoom(0.25f);
  scene.camera->setFocus(0.75f);
  scene.step();

  const auto pose = scene.link.receiver->find<PhPoseSensor>()->latest();
  EXPECT_LT((pose->position - PhVector3f(1.5f, 2.0f, -4.0f)).norm(), 1e-4f);
  EXPECT_GT(std::abs(pose->rotation.dot(scene.node->transform().rotation())),
            1.0f - 1e-6f);
  const auto lens = scene.link.receiver->find<PhLensEncoderSensor>()->latest();
  EXPECT_NEAR(lens->zoom, 0.25f, 1e-6f);
  EXPECT_NEAR(lens->focus, 0.75f, 1e-6f);
  EXPECT_EQ(scene.link.receiver->getRawZoom(), 0x400000);
  for (int i = 0; i < 100 && scene.sender->getStatus().message.find(
                                 "Sending to") == std::string::npos;
       ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_NE(scene.sender->getStatus().message.find("Sending to 127.0.0.1"),
            std::string::npos)
      << scene.sender->getStatus().message;
}

TEST(PhFreeDSender, SendsTheRingsAnEncoderTurns) {
  SentCamera scene;
  scene.camera->setZoom(0.0f);
  scene.camera->setLiveRings(0.5f, 0.2f, std::nullopt);
  scene.sender->setZoomWide(1000);
  scene.sender->setZoomTele(3000);
  scene.step();
  EXPECT_EQ(scene.link.receiver->getRawZoom(), 2000);
  EXPECT_EQ(scene.link.receiver->getRawFocus(),
            static_cast<int>(std::lround(0.2 * 0xFFFFFF)));
}

TEST(PhFreeDSender, SendsFromItsOrigin) {
  SentCamera scene;
  PhNode3d *studio = scene.world.createChild("Studio");
  studio->transform().setPosition(PhVector3f(10.0f, 0.0f, 5.0f));
  studio->transform().setRotation(
      PhQuaternionf::fromEulerYXZ(PhVector3f(0.0f, 1.0f, 0.0f)));
  scene.sender->setOrigin(PhRef<PhNode3d>(studio));
  scene.node->transform().setPosition(PhVector3f(11.0f, 1.5f, 6.0f));
  scene.step();

  const PhMatrix4f expected =
      studio->getWorldMatrix().inverse() * scene.node->getWorldMatrix();
  const auto pose = scene.link.receiver->find<PhPoseSensor>()->latest();
  EXPECT_LT((pose->position -
             PhVector3f(expected(0, 3), expected(1, 3), expected(2, 3)))
                .norm(),
            1e-4f);
  // The studio is turned a radian; the camera is not, so seen from the studio
  // it is turned back by as much.
  const PhQuaternionf back =
      PhQuaternionf::fromEulerYXZ(PhVector3f(0.0f, -1.0f, 0.0f));
  EXPECT_GT(std::abs(pose->rotation.dot(back)), 1.0f - 1e-6f);
}

TEST(PhFreeDSender, StopsWhenDisabled) {
  SentCamera scene;
  scene.step();
  scene.sender->setEnabled(false);
  EXPECT_EQ(scene.sender->getStatus(), PhDiagnostic::notInUse());
  auto pose = scene.link.receiver->find<PhPoseSensor>();
  const uint64_t count = pose->frameCount();
  scene.sender->lateUpdateContent();
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(pose->frameCount(), count);
}

#ifndef _WIN32
TEST(PhFreeDSender, SendsDownASerialLine) {
  SerialEnd line;
  ASSERT_FALSE(line.path.empty());
  PhSerialServer serial;
  ASSERT_TRUE(serial.initialize());
  {
    PhNode3d world{"World"};
    PhNode3d *node = world.createChild("Camera");
    node->transform().setPosition(PhVector3f(0.5f, 1.5f, 1.0f));
    auto component = std::make_shared<PhFreeDSenderComponent3d>();
    PhFreeDSenderComponent3d *sender = component.get();
    node->addComponent(component);
    sender->setSerialServer(&serial);
    sender->setTransport(PhFreeDTransport::Serial);
    sender->setSerialPort(line.path);
    world.sceneLoad();
    for (int i = 0; i < 3; ++i) {
      sender->lateUpdateContent();
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    PhFreeDStream heard;
    const auto got = heard.feed(line.read(100));
    ASSERT_FALSE(got.empty());
    EXPECT_EQ(got.back().camera, 1);
    EXPECT_NEAR(got.back().x, 500.0, 0.1);
    EXPECT_NEAR(got.back().y, 1000.0, 0.1);
    EXPECT_NEAR(got.back().height, 1500.0, 0.1);
    world.sceneUnload();
  }
  serial.finalize();
}
#endif
