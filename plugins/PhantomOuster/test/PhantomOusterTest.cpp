#include <core/PhPointCloud.hpp>
#include <device/range/PhRange.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhUdpSocket.hpp>
#include <os/PhFilePath.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include <PhOusterLidarResource.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <thread>
#include <vector>

#include <gtest/gtest.h>
#include <ouster/core/lidar_frame.h>
#include <ouster/core/xyzlut.h>
#include <ouster/pcap/pcap_packet_source.h>

// No sensor is needed: one revolution recorded from an OS0-32 (the SDK's own
// test data) is replayed, from the file and over loopback UDP, and what comes
// out is checked against the SDK's own reading of the same packets.

namespace os = ouster::sdk;

namespace {

using namespace std::chrono_literals;

const std::filesystem::path kData = PH_OUSTER_TEST_DATA;
const std::filesystem::path kCapture = kData / "OS-0-32-U1_v2.2.0_1024x10.pcap";
const std::filesystem::path kMetadata =
    kData / "OS-0-32-U1_v2.2.0_1024x10.json";

std::string utf8(const std::filesystem::path &path) {
  return PhFilePath::toUtf8(path);
}

// The revolution in the capture, as the SDK reads it: the points with a
// return, in sensor coordinates, in pixel order.
std::vector<PhVector3f> referencePoints() {
  os::pcap::PcapPacketSource source(utf8(kCapture));
  auto info = source.sensor_info().front();
  os::core::FrameBatcher batcher(info);
  os::core::LidarFrame frame(info);
  for (const auto &[index, packet] : source) {
    (void)index;
    if (packet->type() == os::core::PacketType::Lidar &&
        batcher.batch(*packet, frame))
      break;
  }
  // In the sensor's frame, as the plugin publishes them.
  os::core::LidarInfo sensorFrame = *info;
  sensorFrame.sensor_to_body = os::core::mat4d::Identity();
  const os::core::XYZLutT<double> lut(sensorFrame);
  const auto xyz = lut(frame);
  const auto range = frame.field<uint32_t>(os::core::ChanField::RANGE);
  std::vector<PhVector3f> points;
  for (Eigen::Index i = 0; i < range.size(); ++i)
    if (range.data()[i] != 0)
      points.emplace_back(xyz(i, 0), xyz(i, 1), xyz(i, 2));
  return points;
}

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

void expectTheSdksPoints(const PhPointCloud &cloud,
                         const std::vector<PhVector3f> &reference) {
  ASSERT_EQ(cloud.getPointCount(), reference.size());
  for (uint32_t i = 0; i < cloud.getPointCount(); ++i) {
    PhVector3f p;
    ASSERT_TRUE(cloud.readPosition(i, p));
    ASSERT_LT((p - reference[i]).norm(), 1e-4f) << i;
  }
}

// The IMU of a sensor sitting still: gravity, and next to no turning.
void expectAtRest(const PhImuSensor &imu) {
  auto sample = imu.latest();
  ASSERT_TRUE(sample);
  EXPECT_NEAR(sample->accel.norm(), 9.81f, 0.5f);
  EXPECT_LT(sample->gyro.norm(), 0.1f);
  EXPECT_NE(sample->stamp.deviceTimeNs, 0);
}

} // namespace

// What the base holds and what the plugin adds, under the keys an asset already
// has: the settings moved to PhLidarResource, and their names did not.
TEST(PhantomOuster, ItsSettingsSurviveAnAsset) {
  PhOusterLidarResource saved;
  saved.setInput(PhLidarInput::Capture);
  saved.setCapturePath("project://take.pcap");
  saved.setCaptureRate(50.0f);
  saved.setHostname("os-1.local");
  saved.setMinDistance(1.0f);
  saved.setIntensity(PhOusterIntensity::Signal);
  saved.setImu(false);
  const PhArchive node = PhReflectionArchive::save(&saved, saved.getTypeInfo());
  for (const char *key : {"input", "capturePath", "captureRate", "hostname",
                          "minDistance", "intensity", "imu"})
    EXPECT_TRUE(node.has(key)) << key;
  EXPECT_EQ(node.find("input")->asString(), "Capture");

  PhOusterLidarResource loaded;
  ASSERT_TRUE(PhReflectionArchive::load(&loaded, loaded.getTypeInfo(), node));
  EXPECT_EQ(loaded.getInput(), PhLidarInput::Capture);
  EXPECT_EQ(loaded.getCapturePath(), "project://take.pcap");
  EXPECT_FLOAT_EQ(loaded.getCaptureRate(), 50.0f);
  EXPECT_EQ(loaded.getHostname(), "os-1.local");
  EXPECT_FLOAT_EQ(loaded.getMinDistance(), 1.0f);
  EXPECT_EQ(loaded.getIntensity(), PhOusterIntensity::Signal);
  EXPECT_FALSE(loaded.getImu());
  EXPECT_FALSE(loaded.find<PhImuSensor>("IMU"));
}

TEST(PhantomOuster, DeclaresItsSensorsInTheSensorsFrame) {
  PhOusterLidarResource lidar;
  auto points = lidar.find<PhPointCloudSensor>("Points");
  ASSERT_TRUE(points);
  EXPECT_TRUE(lidar.find<PhImuSensor>("IMU"));

  // The sensor looks down the device's +z, its left is the device's -x, its
  // up the device's -y: the optical frame every device is in.
  const PhMatrix4f pose = points->toDevice();
  auto turn = [&](float x, float y, float z) {
    const auto q = pose * PhVector4f(x, y, z, 1.0f);
    return PhVector3f(q(0), q(1), q(2));
  };
  EXPECT_TRUE(turn(1, 0, 0).isApprox(PhVector3f(0, 0, 1)));
  EXPECT_TRUE(turn(0, 1, 0).isApprox(PhVector3f(-1, 0, 0)));
  EXPECT_TRUE(turn(0, 0, 1).isApprox(PhVector3f(0, -1, 0)));

  lidar.setImu(false);
  EXPECT_FALSE(lidar.find<PhImuSensor>());
  EXPECT_EQ(lidar.find<PhPointCloudSensor>("Points"), points);
}

TEST(PhantomOuster, OnlyTakesModesTheSensorsHave) {
  PhOusterLidarResource lidar;
  EXPECT_EQ(lidar.getLidarMode(), "");
  lidar.setLidarMode("1024x20");
  EXPECT_EQ(lidar.getLidarMode(), "1024x20");
  lidar.setLidarMode("1000x7");
  EXPECT_EQ(lidar.getLidarMode(), "1024x20");
  lidar.setLidarMode("");
  EXPECT_EQ(lidar.getLidarMode(), "");
  EXPECT_NE(lidar.lidarModeChoices().find("2048x10\t2048 columns, 10 Hz"),
            std::string::npos);
}

TEST(PhantomOuster, ReplaysACapture) {
  const auto reference = referencePoints();
  ASSERT_GT(reference.size(), 1000u);

  PhOusterLidarResource lidar;
  lidar.setInput(PhLidarInput::Capture);
  // Its metadata is found beside it.
  lidar.setCapturePath(utf8(kCapture));
  auto points = lidar.find<PhPointCloudSensor>("Points");
  auto imu = lidar.find<PhImuSensor>("IMU");
  lidar.enable();

  auto frame = frameAfter(*points, 0, 5s);
  ASSERT_TRUE(frame) << "no revolution from the capture";
  ASSERT_TRUE(frame->points);
  expectTheSdksPoints(*frame->points, reference);
  EXPECT_NE(frame->stamp.deviceTimeNs, 0);
  EXPECT_TRUE(eventually([&] { return imu->frameCount() > 0; }, 2s));
  expectAtRest(*imu);
  EXPECT_TRUE(eventually([&] { return lidar.isStreaming(); }, 1s));
  EXPECT_EQ(lidar.getSerialNumber(), "992137000142");
  EXPECT_EQ(lidar.getProductLine(), "OS-0-32-U1");

  // Cut from the next revolution on, without reconnecting.
  lidar.setMaxDistance(2.0f);
  auto near = frameAfter(*points, points->frameCount() + 1, 5s);
  ASSERT_TRUE(near && near->points);
  EXPECT_LT(near->points->getPointCount(), reference.size());
  for (uint32_t i = 0; i < near->points->getPointCount(); ++i) {
    PhVector3f p;
    ASSERT_TRUE(near->points->readPosition(i, p));
    // Range is measured from the beam's origin, a few centimetres out.
    ASSERT_LT(p.norm(), 2.1f) << i;
  }

  lidar.disable();
  EXPECT_FALSE(lidar.isStreaming());
}

TEST(PhantomOuster, HearsASensorOnTheNetwork) {
  // Away from the sensor's own ports, so a real one on this network is not in
  // the way. With the metadata given, the sensor's web API is never asked.
  constexpr uint16_t kLidar = 47502;
  constexpr uint16_t kImu = 47503;
  const auto reference = referencePoints();

  PhOusterLidarResource lidar;
  lidar.setHostname("127.0.0.1");
  lidar.setMetadataPath(utf8(kMetadata));
  lidar.setLidarPort(kLidar);
  lidar.setImuPort(kImu);
  auto points = lidar.find<PhPointCloudSensor>("Points");
  auto imu = lidar.find<PhImuSensor>("IMU");
  lidar.enable();

  // The packets of the capture, as the sensor sent them.
  std::vector<std::pair<uint16_t, std::vector<uint8_t>>> packets;
  {
    os::pcap::PcapPacketSource source(utf8(kCapture));
    for (const auto &[index, packet] : source) {
      (void)index;
      packets.emplace_back(
          packet->type() == os::core::PacketType::Lidar ? kLidar : kImu,
          packet->buf);
    }
  }
  ASSERT_FALSE(packets.empty());

  PhUdpSocket socket;
  ASSERT_TRUE(socket.open());
  // Until it is heard: the driver may not be listening yet when the first
  // revolutions go out, and UDP drops what nobody listens for.
  PhPointCloudSensor::FramePtr frame;
  const auto deadline = std::chrono::steady_clock::now() + 10s;
  while (!frame && std::chrono::steady_clock::now() < deadline) {
    for (const auto &[port, bytes] : packets) {
      socket.sendTo(bytes.data(), bytes.size(),
                    PhEndpoint(PhIpAddress::loopback(), port));
      std::this_thread::sleep_for(1ms); // the sensor's own pace, roughly
    }
    if (points->frameCount() > 0)
      frame = points->latest();
  }
  ASSERT_TRUE(frame) << "nothing heard on port " << kLidar;
  ASSERT_TRUE(frame->points);
  expectTheSdksPoints(*frame->points, reference);
  EXPECT_TRUE(eventually([&] { return imu->frameCount() > 0; }, 1s));
  expectAtRest(*imu);
  EXPECT_TRUE(eventually([&] { return lidar.isStreaming(); }, 1s));

  lidar.disable();
  EXPECT_FALSE(lidar.isStreaming());
}

TEST(PhantomOuster, ACaptureWithoutItsFileIsNotStreaming) {
  PhOusterLidarResource lidar;
  lidar.setInput(PhLidarInput::Capture);
  lidar.setCapturePath(utf8(kData / "missing.pcap"));
  lidar.enable();
  std::this_thread::sleep_for(300ms);
  EXPECT_FALSE(lidar.isStreaming());
  lidar.disable();
}
