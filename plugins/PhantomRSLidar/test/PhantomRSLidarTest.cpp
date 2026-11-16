#include <core/PhPointCloud.hpp>
#include <device/range/PhRange.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhUdpSocket.hpp>
#include <os/PhFilePath.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include <PhRSLidarResource.hpp>

#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

#include <gtest/gtest.h>
#include <rs_driver/api/lidar_driver.hpp>
#include <rs_driver/msg/point_cloud_msg.hpp>

// No scanner is needed: an RS-LiDAR-16 is played here, its packets laid out
// with rs_driver's own structures, so what is tested is everything between
// the wire and the sensor -- sockets or a capture, the decoder, the frame
// split, the turn into the engine's point cloud.

namespace rs = robosense::lidar;

namespace {

using namespace std::chrono_literals;

// Network byte order, whatever the host's.
void putBigEndian(void *field, uint16_t value) {
  const uint8_t bytes[2] = {static_cast<uint8_t>(value >> 8),
                            static_cast<uint8_t>(value & 0xff)};
  std::memcpy(field, bytes, 2);
}

template <typename T> std::vector<uint8_t> bytesOf(const T &packet) {
  const auto *begin = reinterpret_cast<const uint8_t *>(&packet);
  return std::vector<uint8_t>(begin, begin + sizeof(T));
}

constexpr uint16_t kAzimuthStep = 40; // per block, 0.01 degrees
constexpr int kBlocksPerRevolution = 36000 / kAzimuthStep;
constexpr int kPacketsPerRevolution = kBlocksPerRevolution / 12;
constexpr uint16_t kDistance = 200; // 1 m at 5 mm
constexpr uint8_t kWeak = 50;
constexpr uint8_t kStrong = 150;

// Its calibration: 600 rpm, single return, every laser level, serial
// 01 02 03 04 05 06.
std::vector<uint8_t> rs16Difop() {
  static_assert(sizeof(rs::RS16DifopPkt) == 1248);
  rs::RS16DifopPkt packet;
  std::memset(&packet, 0, sizeof(packet));
  const uint8_t id[] = {0xA5, 0xFF, 0x00, 0x5A, 0x11, 0x11, 0x55, 0x55};
  std::memcpy(packet.id, id, sizeof(id));
  putBigEndian(&packet.rpm, 600);
  putBigEndian(&packet.fov.start_angle, 0);
  putBigEndian(&packet.fov.end_angle, 36000);
  packet.return_mode = 0x01;
  for (uint8_t i = 0; i < 6; ++i)
    packet.sn.num[i] = i + 1;
  return bytesOf(packet);
}

// Twelve blocks of the sweep from block `block` on: every return 1 m away,
// weak and strong in turn.
std::vector<uint8_t> rs16Msop(int &block) {
  static_assert(sizeof(rs::RS16MsopPkt) == 1248);
  rs::RS16MsopPkt packet;
  std::memset(&packet, 0, sizeof(packet));
  const uint8_t id[] = {0x55, 0xAA, 0x05, 0x0A, 0x5A, 0xA5, 0x50, 0xA0};
  std::memcpy(packet.header.id, id, sizeof(id));
  for (auto &b : packet.blocks) {
    b.id[0] = 0xFF;
    b.id[1] = 0xEE;
    putBigEndian(
        &b.azimuth,
        static_cast<uint16_t>((block++ % kBlocksPerRevolution) * kAzimuthStep));
    for (int c = 0; c < 32; ++c) {
      putBigEndian(&b.channels[c].distance, kDistance);
      b.channels[c].intensity = c % 2 ? kStrong : kWeak;
    }
  }
  return bytesOf(packet);
}

// A classic pcap of UDP over Ethernet, as tcpdump writes one.
class CaptureWriter {
public:
  explicit CaptureWriter(const std::filesystem::path &path)
      : _out(path, std::ios::binary) {
    put32(0xa1b2c3d4);
    put16(2);
    put16(4);
    put32(0); // thiszone
    put32(0); // sigfigs
    put32(65535);
    put32(1); // Ethernet
  }

  void add(uint16_t port, const std::vector<uint8_t> &payload) {
    std::vector<uint8_t> frame(14, 0);
    frame[12] = 0x08; // IPv4
    const uint16_t ipLength = static_cast<uint16_t>(20 + 8 + payload.size());
    const uint8_t ip[20] = {0x45,
                            0,
                            uint8_t(ipLength >> 8),
                            uint8_t(ipLength),
                            0,
                            0,
                            0x40,
                            0,
                            64,
                            17,
                            0,
                            0,
                            192,
                            168,
                            1,
                            200,
                            192,
                            168,
                            1,
                            102};
    frame.insert(frame.end(), ip, ip + 20);
    const uint16_t udpLength = static_cast<uint16_t>(8 + payload.size());
    const uint8_t udp[8] = {uint8_t(6699 >> 8),
                            uint8_t(6699 & 0xff),
                            uint8_t(port >> 8),
                            uint8_t(port),
                            uint8_t(udpLength >> 8),
                            uint8_t(udpLength),
                            0,
                            0};
    frame.insert(frame.end(), udp, udp + 8);
    frame.insert(frame.end(), payload.begin(), payload.end());

    _usec += 1300; // an RS16 packet's worth
    put32(static_cast<uint32_t>(_usec / 1000000));
    put32(static_cast<uint32_t>(_usec % 1000000));
    put32(static_cast<uint32_t>(frame.size()));
    put32(static_cast<uint32_t>(frame.size()));
    _out.write(reinterpret_cast<const char *>(frame.data()),
               static_cast<std::streamsize>(frame.size()));
  }

private:
  void put16(uint16_t v) { _out.write(reinterpret_cast<const char *>(&v), 2); }
  void put32(uint32_t v) { _out.write(reinterpret_cast<const char *>(&v), 4); }

  std::ofstream _out;
  uint64_t _usec = 0;
};

// The first frame published after `after`, or null by `timeout`.
PhPointCloudSensor::FramePtr frameAfter(const PhPointCloudSensor &sensor,
                                        uint64_t after,
                                        std::chrono::milliseconds timeout) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (sensor.frameCount() > after)
      return sensor.latest();
    std::this_thread::sleep_for(10ms);
  }
  return nullptr;
}

template <typename Predicate>
bool eventually(Predicate predicate, std::chrono::milliseconds timeout) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (predicate())
      return true;
    std::this_thread::sleep_for(10ms);
  }
  return predicate();
}

// Every return lies on the 1 m ring the packets describe (plus the RS16's
// lens offset), level, and as strong as `intensity`.
void expectTheRing(const PhPointCloud &cloud, uint8_t intensity) {
  ASSERT_GT(cloud.getPointCount(), 0u);
  for (uint32_t i = 0; i < cloud.getPointCount(); ++i) {
    PhVector3f p;
    float strength = 0.0f;
    ASSERT_TRUE(cloud.readPosition(i, p));
    ASSERT_TRUE(cloud.readIntensity(i, strength));
    const float radius = std::hypot(p.x(), p.y());
    ASSERT_GT(radius, 0.95f) << i;
    ASSERT_LT(radius, 1.1f) << i;
    ASSERT_NEAR(p.z(), 0.0f, 1e-3f) << i;
    ASSERT_EQ(strength, static_cast<float>(intensity)) << i;
  }
}

std::filesystem::path scratchFile(const std::string &name) {
  const auto dir =
      std::filesystem::temp_directory_path() /
      ("PhantomRSLidarTest-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directories(dir);
  return dir / name;
}

} // namespace

// What the base holds and what the plugin adds, under the keys an asset already
// has: the settings moved to PhLidarResource, and their names did not.
TEST(PhantomRSLidar, ItsSettingsSurviveAnAsset) {
  PhRSLidarResource saved;
  saved.setModel("RS16");
  saved.setInput(PhLidarInput::Capture);
  saved.setCapturePath("project://take.pcap");
  saved.setCaptureRepeat(false);
  saved.setCaptureRate(2.0f);
  saved.setMinDistance(0.5f);
  saved.setMaxDistance(40.0f);
  saved.setImuPort(6688);
  saved.setMinIntensity(10);
  const PhArchive node = PhReflectionArchive::save(&saved, saved.getTypeInfo());
  for (const char *key :
       {"model", "input", "capturePath", "captureRepeat", "captureRate",
        "minDistance", "maxDistance", "imuPort", "minIntensity"})
    EXPECT_TRUE(node.has(key)) << key;
  // By name, as an asset written before the base has it.
  EXPECT_EQ(node.find("input")->asString(), "Capture");

  PhRSLidarResource loaded;
  ASSERT_TRUE(PhReflectionArchive::load(&loaded, loaded.getTypeInfo(), node));
  EXPECT_EQ(loaded.getModel(), "RS16");
  EXPECT_EQ(loaded.getInput(), PhLidarInput::Capture);
  EXPECT_EQ(loaded.getCapturePath(), "project://take.pcap");
  EXPECT_FALSE(loaded.getCaptureRepeat());
  EXPECT_FLOAT_EQ(loaded.getCaptureRate(), 2.0f);
  EXPECT_FLOAT_EQ(loaded.getMinDistance(), 0.5f);
  EXPECT_FLOAT_EQ(loaded.getMaxDistance(), 40.0f);
  EXPECT_EQ(loaded.getImuPort(), 6688);
  EXPECT_TRUE(loaded.find<PhImuSensor>("IMU"));
  EXPECT_EQ(loaded.getMinIntensity(), 10);
}

TEST(PhantomRSLidar, RateIsBoundedByTheDriver) {
  PhRSLidarResource lidar;
  lidar.setCaptureRate(50.0f);
  EXPECT_FLOAT_EQ(lidar.getCaptureRate(), 10.0f);
}

TEST(PhantomRSLidar, DeclaresItsPointsInTheScannersFrame) {
  PhRSLidarResource lidar;
  auto points = lidar.find<PhPointCloudSensor>("Points");
  ASSERT_TRUE(points);
  EXPECT_FALSE(lidar.find<PhImuSensor>());

  // The scanner looks down the device's +z, its left is the device's -x, its
  // up the device's -y: the optical frame every device is in.
  const PhMatrix4f pose = points->toDevice();
  auto turn = [&](float x, float y, float z) {
    const auto q = pose * PhVector4f(x, y, z, 1.0f);
    return PhVector3f(q(0), q(1), q(2));
  };
  EXPECT_TRUE(turn(1, 0, 0).isApprox(PhVector3f(0, 0, 1)));
  EXPECT_TRUE(turn(0, 1, 0).isApprox(PhVector3f(-1, 0, 0)));
  EXPECT_TRUE(turn(0, 0, 1).isApprox(PhVector3f(0, -1, 0)));

  // Kept across a redeclaration, so whoever holds it keeps receiving.
  lidar.setImuPort(6688);
  EXPECT_TRUE(lidar.find<PhImuSensor>("IMU"));
  EXPECT_EQ(lidar.find<PhPointCloudSensor>("Points"), points);
  lidar.setImuPort(0);
  EXPECT_FALSE(lidar.find<PhImuSensor>());
}

TEST(PhantomRSLidar, OnlyTakesModelsRsDriverDecodes) {
  PhRSLidarResource lidar;
  EXPECT_EQ(lidar.getModel(), "RSAIRY");
  // rs_driver exits the process on a type it does not know, so a bad name
  // must never reach it.
  lidar.setModel("NOT_A_LIDAR");
  EXPECT_EQ(lidar.getModel(), "RSAIRY");
  lidar.setModel("RSHELIOS");
  EXPECT_EQ(lidar.getModel(), "RSHELIOS");

  const std::string choices = lidar.modelChoices();
  EXPECT_NE(choices.find("RSAIRY\tAiry"), std::string::npos);
  EXPECT_NE(choices.find("RSM1\tM1"), std::string::npos);
}

TEST(PhantomRSLidar, ReplaysACapture) {
  const auto path = scratchFile("rs16.pcap");
  {
    CaptureWriter capture(path);
    capture.add(7788, rs16Difop());
    int block = 0;
    // Whole revolutions, so every frame is one even as it repeats.
    for (int i = 0; i < kPacketsPerRevolution * 3; ++i)
      capture.add(6699, rs16Msop(block));
  }

  PhRSLidarResource lidar;
  lidar.setModel("RS16");
  lidar.setInput(PhLidarInput::Capture);
  lidar.setCapturePath(PhFilePath::toUtf8(path));
  lidar.setMinIntensity(100);
  auto points = lidar.find<PhPointCloudSensor>("Points");
  lidar.enable();

  auto frame = frameAfter(*points, 0, 5s);
  ASSERT_TRUE(frame) << "no frame from the capture";
  ASSERT_TRUE(frame->points);
  // One revolution, the weak half dropped.
  EXPECT_EQ(frame->points->getPointCount(),
            static_cast<uint32_t>(kBlocksPerRevolution * 32 / 2));
  expectTheRing(*frame->points, kStrong);
  EXPECT_TRUE(eventually([&] { return lidar.isStreaming(); }, 1s));
  EXPECT_TRUE(eventually(
      [&] { return lidar.getSerialNumber() == "010203040506"; }, 2s));

  // Applied from the next frame, without a restart.
  lidar.setMinIntensity(0);
  auto all = frameAfter(*points, points->frameCount() + 1, 5s);
  ASSERT_TRUE(all && all->points);
  EXPECT_EQ(all->points->getPointCount(),
            static_cast<uint32_t>(kBlocksPerRevolution * 32));

  lidar.disable();
  EXPECT_FALSE(lidar.isStreaming());
  std::filesystem::remove_all(path.parent_path());
}

TEST(PhantomRSLidar, HearsAScannerOnTheNetwork) {
  // Away from the scanner's own ports, so a real one on this network is not
  // in the way.
  constexpr uint16_t kMsop = 46699;
  constexpr uint16_t kDifop = 47788;

  PhRSLidarResource lidar;
  lidar.setModel("RS16");
  lidar.setHostAddress("127.0.0.1");
  lidar.setMsopPort(kMsop);
  lidar.setDifopPort(kDifop);
  auto points = lidar.find<PhPointCloudSensor>("Points");
  lidar.enable();

  PhUdpSocket socket;
  ASSERT_TRUE(socket.open());
  const PhEndpoint msop(PhIpAddress::loopback(), kMsop);
  const PhEndpoint difop(PhIpAddress::loopback(), kDifop);
  const auto calibration = rs16Difop();

  // Until it is heard: the driver may not be listening yet when the first
  // revolutions go out, and UDP drops what nobody listens for.
  int block = 0;
  PhPointCloudSensor::FramePtr frame;
  const auto deadline = std::chrono::steady_clock::now() + 10s;
  while (!frame && std::chrono::steady_clock::now() < deadline) {
    socket.sendTo(calibration.data(), calibration.size(), difop);
    for (int i = 0; i < kPacketsPerRevolution; ++i) {
      const auto packet = rs16Msop(block);
      socket.sendTo(packet.data(), packet.size(), msop);
      if (i % 8 == 7)
        std::this_thread::sleep_for(1ms); // a socket buffer's worth at most
    }
    if (points->frameCount() > 0)
      frame = points->latest();
  }
  ASSERT_TRUE(frame) << "nothing heard on port " << kMsop;
  ASSERT_TRUE(frame->points);
  EXPECT_GT(frame->points->getPointCount(), 0u);
  EXPECT_LE(frame->points->getPointCount(),
            static_cast<uint32_t>(kBlocksPerRevolution * 32));
  for (uint32_t i = 0; i < frame->points->getPointCount(); ++i) {
    PhVector3f p;
    ASSERT_TRUE(frame->points->readPosition(i, p));
    ASSERT_NEAR(p.z(), 0.0f, 1e-3f);
  }
  // The driver thread says so on its next look.
  EXPECT_TRUE(eventually([&] { return lidar.isStreaming(); }, 1s));

  lidar.disable();
  EXPECT_FALSE(lidar.isStreaming());
}

TEST(PhantomRSLidar, AMissingCaptureIsNotStreaming) {
  PhRSLidarResource lidar;
  lidar.setModel("RS16");
  lidar.setInput(PhLidarInput::Capture);
  lidar.setCapturePath(PhFilePath::toUtf8(scratchFile("missing.pcap")));
  lidar.enable();
  std::this_thread::sleep_for(300ms);
  EXPECT_FALSE(lidar.isStreaming());
  lidar.disable();
}
