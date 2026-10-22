#include <PhImage.hpp>
#include <PhRealsenseProvider.hpp>
#include <PhSensorOps.hpp>
#include <PhSensorServer.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <gtest/gtest.h>
#include <thread>
#include <vector>

// Runs against the camera on this machine. With none attached every test
// skips: there is nothing a mock could tell us about librealsense that the
// engine's own mock does not already cover.
//
// PH_REALSENSE_SNAPSHOT_DIR, when set, receives what the camera saw (colour,
// colourised depth, infrared) as PNGs, for a person to look at.

namespace {

class RealsenseTest : public ::testing::Test {
protected:
  void SetUp() override {
    auto provider = std::make_shared<PhRealsenseProvider>();
    const auto devices = provider->listDevices();
    if (devices.empty())
      GTEST_SKIP() << "no RealSense camera attached";
    ASSERT_TRUE(server.initialize());
    server.registerProvider(provider);
    device = devices.front();
    deviceId = std::string(PhRealsenseProvider::kName) + ":" + device.id;
  }

  void TearDown() override { server.finalize(); }

  bool offers(PhSensorStreamKind kind, int index = 0) const {
    return std::ranges::any_of(device.streams, [&](const auto &s) {
      return s.kind == kind && s.index == index;
    });
  }

  // A camera takes a second or two to start, and its first frames are its
  // auto exposure settling: wait for a few.
  PhSensorServer::FrameSetPtr framesAfter(uint64_t sequence,
                                          PhSensorStreamKind kind) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (std::chrono::steady_clock::now() < deadline) {
      auto frames = server.latestFrames(deviceId);
      if (frames && frames->sequence > sequence && frames->find(kind))
        return frames;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return nullptr;
  }

  static PhSensorConfig streams(std::initializer_list<PhSensorStreamKind> kinds) {
    PhSensorConfig config;
    for (PhSensorStreamKind kind : kinds) {
      PhSensorStreamRequest request;
      request.kind = kind;
      config.streams.push_back(request);
    }
    return config;
  }

  static void snapshot(const std::shared_ptr<const PhImage> &image,
                       const char *name) {
    const char *dir = std::getenv("PH_REALSENSE_SNAPSHOT_DIR");
    if (!dir || !image)
      return;
    const auto path = std::filesystem::path(dir) / name;
    EXPECT_TRUE(image->save(path.string().c_str())) << path;
  }

  PhSensorServer server;
  PhSensorDeviceInfo device;
  std::string deviceId;
};

} // namespace

TEST_F(RealsenseTest, ListsTheCameraAndItsStreams) {
  EXPECT_FALSE(device.serial.empty());
  EXPECT_NE(device.name.find("RealSense"), std::string::npos) << device.name;
  EXPECT_TRUE(offers(PhSensorStreamKind::Depth));
  EXPECT_TRUE(offers(PhSensorStreamKind::Color));

  bool listed = false;
  for (const auto &info : server.listDevices())
    listed = listed || info.id == deviceId;
  EXPECT_TRUE(listed);
  std::cout << "camera: " << device.name << " (" << device.serial << "), "
            << device.streams.size() << " streams\n";
}

TEST_F(RealsenseTest, StreamsDepthInMetresWithCalibration) {
  const auto subscription = server.subscribe(
      deviceId, streams({PhSensorStreamKind::Depth, PhSensorStreamKind::Color,
                         PhSensorStreamKind::Infrared}));
  ASSERT_NE(subscription, 0u);
  ASSERT_TRUE(framesAfter(0, PhSensorStreamKind::Depth));
  auto frames = framesAfter(30, PhSensorStreamKind::Depth);
  ASSERT_TRUE(frames);

  const PhSensorFrame *depth = frames->find(PhSensorStreamKind::Depth);
  ASSERT_TRUE(depth->image);
  EXPECT_EQ(depth->image->format(), PhPixelFormat::R32F);
  EXPECT_TRUE(depth->intrinsics.isValid());
  EXPECT_EQ(depth->intrinsics.width, depth->image->width());
  EXPECT_NE(depth->deviceTimeNs, 0);

  // Whatever the camera is pointed at, most of what it sees is within its
  // working range, in metres -- not millimetres, not raw units.
  const auto *values = reinterpret_cast<const float *>(depth->image->data());
  const size_t count =
      static_cast<size_t>(depth->image->width()) * depth->image->height();
  std::vector<float> valid;
  for (size_t i = 0; i < count; ++i)
    if (values[i] > 0.0f)
      valid.push_back(values[i]);
  ASSERT_GT(valid.size(), count / 10) << "almost no depth: is the lens covered?";
  std::nth_element(valid.begin(), valid.begin() + valid.size() / 2,
                   valid.end());
  const float median = valid[valid.size() / 2];
  EXPECT_GT(median, 0.1f);
  EXPECT_LT(median, 10.0f);
  std::cout << "depth " << depth->image->width() << "x"
            << depth->image->height() << ", median " << median << " m, "
            << (100 * valid.size() / count) << "% valid\n";

  const PhSensorFrame *color = frames->find(PhSensorStreamKind::Color);
  ASSERT_NE(color, nullptr);
  ASSERT_TRUE(color->image);
  EXPECT_EQ(color->image->format(), PhPixelFormat::RGB8);
  // Depth is the reference; colour sits a few centimetres along the
  // baseline.
  EXPECT_TRUE(depth->toDevice.isIdentity(1e-6f));
  const float baseline = std::abs(color->toDevice(0, 3));
  EXPECT_GT(baseline, 0.005f);
  EXPECT_LT(baseline, 0.1f);

  const PhSensorFrame *infrared = frames->find(PhSensorStreamKind::Infrared);
  ASSERT_NE(infrared, nullptr);
  EXPECT_EQ(infrared->image->format(), PhPixelFormat::R8);

  snapshot(color->image, "realsense_color.png");
  snapshot(PhSensorOps::colorizeDepth(*depth->image, 0.2f, 4.0f),
           "realsense_depth.png");
  snapshot(infrared->image, "realsense_infrared.png");

  PhPointCloud cloud = PhSensorOps::framesToPointCloud(*frames);
  EXPECT_GT(cloud.getPointCount(), count / 10);

  server.unsubscribe(subscription);
}

TEST_F(RealsenseTest, AlignsDepthOntoTheColourGrid) {
  PhSensorConfig config =
      streams({PhSensorStreamKind::Depth, PhSensorStreamKind::Color});
  config.alignDepthToColor = true;
  const auto subscription = server.subscribe(deviceId, config);
  ASSERT_NE(subscription, 0u);
  auto frames = framesAfter(10, PhSensorStreamKind::Depth);
  ASSERT_TRUE(frames);

  EXPECT_TRUE(frames->depthAlignedToColor);
  const PhSensorFrame *depth = frames->find(PhSensorStreamKind::Depth);
  const PhSensorFrame *color = frames->find(PhSensorStreamKind::Color);
  ASSERT_NE(depth, nullptr);
  ASSERT_NE(color, nullptr);
  EXPECT_EQ(depth->image->width(), color->image->width());
  EXPECT_EQ(depth->image->height(), color->image->height());
  EXPECT_EQ(depth->intrinsics, color->intrinsics);

  // Coloured, because the two now share a grid.
  PhPointCloud cloud = PhSensorOps::framesToPointCloud(*frames);
  ASSERT_GT(cloud.getPointCount(), 0u);
  snapshot(PhSensorOps::colorizeDepth(*depth->image, 0.2f, 4.0f),
           "realsense_depth_aligned.png");

  server.unsubscribe(subscription);
}

TEST_F(RealsenseTest, HonoursARequestedProfile) {
  PhSensorConfig config = streams({PhSensorStreamKind::Depth});
  config.streams[0].width = 640;
  config.streams[0].height = 480;
  config.streams[0].fps = 30;
  const auto subscription = server.subscribe(deviceId, config);
  ASSERT_NE(subscription, 0u);
  auto frames = framesAfter(0, PhSensorStreamKind::Depth);
  ASSERT_TRUE(frames);
  const PhSensorFrame *depth = frames->find(PhSensorStreamKind::Depth);
  EXPECT_EQ(depth->image->width(), 640);
  EXPECT_EQ(depth->image->height(), 480);
  server.unsubscribe(subscription);
}

TEST_F(RealsenseTest, ReportsGravityFromTheImu) {
  if (!offers(PhSensorStreamKind::Accel) || !offers(PhSensorStreamKind::Gyro))
    GTEST_SKIP() << device.name << " has no IMU";
  const auto subscription = server.subscribe(
      deviceId, streams({PhSensorStreamKind::Depth, PhSensorStreamKind::Accel,
                         PhSensorStreamKind::Gyro}));
  ASSERT_NE(subscription, 0u);
  auto frames = framesAfter(10, PhSensorStreamKind::Accel);
  ASSERT_TRUE(frames);

  const PhSensorFrame *accel = frames->find(PhSensorStreamKind::Accel);
  ASSERT_EQ(accel->values.size(), 3u);
  const float g = std::sqrt(accel->values[0] * accel->values[0] +
                            accel->values[1] * accel->values[1] +
                            accel->values[2] * accel->values[2]);
  // At rest on a desk: gravity, give or take calibration and a nudge.
  EXPECT_NEAR(g, 9.8f, 1.5f);
  std::cout << "accel (" << accel->values[0] << ", " << accel->values[1]
            << ", " << accel->values[2] << ") |g| = " << g << "\n";

  const PhSensorFrame *gyro = frames->find(PhSensorStreamKind::Gyro);
  ASSERT_NE(gyro, nullptr);
  EXPECT_EQ(gyro->values.size(), 3u);
  server.unsubscribe(subscription);
}

TEST_F(RealsenseTest, ExposesAndChangesSettings) {
  const auto subscription =
      server.subscribe(deviceId, streams({PhSensorStreamKind::Depth}));
  ASSERT_NE(subscription, 0u);
  ASSERT_TRUE(framesAfter(0, PhSensorStreamKind::Depth));

  const auto options = server.getOptions(deviceId);
  ASSERT_FALSE(options.empty());
  const auto emitter =
      std::ranges::find_if(options, [](const PhSensorOption &option) {
        return option.name == "Stereo Module/Emitter Enabled";
      });
  ASSERT_NE(emitter, options.end());
  const float original = emitter->value;

  ASSERT_TRUE(server.setOption(deviceId, "Stereo Module/Emitter Enabled", 0.0f));
  for (const auto &option : server.getOptions(deviceId))
    if (option.name == "Stereo Module/Emitter Enabled")
      EXPECT_EQ(option.value, 0.0f);
  EXPECT_TRUE(
      server.setOption(deviceId, "Stereo Module/Emitter Enabled", original));
  EXPECT_FALSE(server.setOption(deviceId, "Stereo Module/No Such", 1.0f));
  server.unsubscribe(subscription);
}
