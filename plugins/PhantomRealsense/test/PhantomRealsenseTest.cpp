#include <core/PhImage.hpp>
#include <device/depthcamera/PhDepthCamera.hpp>
#include <media/PhMediaPlayback.hpp>
#include <media/PhMediaSource.hpp>
#include <scene/3d/components/PhSensorComponent3d.hpp>
#include <PhRealsenseDeviceResource.hpp>
#include <PhRealsenseRegistration.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// Runs against the camera on this machine. With none attached every test
// skips: what a mock could say about the engine's side is said by the
// engine's own sensor tests.
//
// PH_REALSENSE_SNAPSHOT_DIR, when set, receives what the camera saw (colour,
// colourised depth, the 2D sensor video) as PNGs, for a person to look at.

namespace {

class RealsenseTest : public ::testing::Test {
protected:
  void SetUp() override {
    device = std::make_shared<PhRealsenseDeviceResource>();
    if (device->getDeviceListStr().empty())
      GTEST_SKIP() << "no RealSense camera attached";
  }

  void TearDown() override {
    if (device)
      while (device->isEnabled())
        device->disable();
  }

  // A camera takes a second or two to start, and its first frames are its
  // auto exposure settling: wait for a few.
  template <typename S>
  typename S::FramePtr frameAfter(const std::shared_ptr<S> &sensor,
                                  uint64_t count) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (std::chrono::steady_clock::now() < deadline) {
      if (sensor && sensor->frameCount() > count)
        return sensor->latest();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return nullptr;
  }

  static void snapshot(const std::shared_ptr<const PhImage> &image,
                       const char *name) {
    const char *dir = std::getenv("PH_REALSENSE_SNAPSHOT_DIR");
    if (!dir || !image)
      return;
    const auto path = std::filesystem::path(dir) / name;
    EXPECT_TRUE(image->save(path.string().c_str())) << path;
  }

  std::shared_ptr<PhRealsenseDeviceResource> device;
};

} // namespace

// The driver's own registration against librealsense's, on the same frames:
// it has to see the same colour at the same depth pixel, and be cheaper.
TEST_F(RealsenseTest, RegistersColourAsLibrealsenseDoesFaster) {
  rs2::pipeline pipeline;
  rs2::config cfg;
  cfg.enable_stream(RS2_STREAM_DEPTH, RS2_FORMAT_Z16);
  cfg.enable_stream(RS2_STREAM_COLOR, RS2_FORMAT_RGB8);
  rs2::pipeline_profile profile = pipeline.start(cfg);
  auto depthProfile =
      profile.get_stream(RS2_STREAM_DEPTH).as<rs2::video_stream_profile>();
  auto colorProfile =
      profile.get_stream(RS2_STREAM_COLOR).as<rs2::video_stream_profile>();
  const float scale =
      profile.get_device().first<rs2::depth_sensor>().get_depth_scale();
  auto registration =
      PhRealsenseColorRegistration::make(depthProfile, colorProfile);
  if (!registration) {
    pipeline.stop();
    GTEST_SKIP() << "this camera's lenses need rs2::align";
  }

  rs2::align align(RS2_STREAM_DEPTH);
  const int w = depthProfile.width(), h = depthProfile.height();
  PhImage metres(w, h, PhPixelFormat::R32F);
  PhImage ours(w, h, PhPixelFormat::RGB8);
  double alignMs = 0.0, oursMs = 0.0;
  size_t both = 0, close = 0, agreeOnValid = 0, total = 0;
  for (int i = 0; i < 60; ++i) {
    rs2::frameset set = pipeline.wait_for_frames();
    if (i < 30)
      continue; // auto exposure settling
    auto t0 = std::chrono::steady_clock::now();
    rs2::frameset aligned = align.process(set);
    auto t1 = std::chrono::steady_clock::now();
    ASSERT_TRUE(registration->process(
        set.get_depth_frame(), set.get_color_frame(), scale, metres, ours));
    auto t2 = std::chrono::steady_clock::now();
    alignMs += std::chrono::duration<double, std::milli>(t1 - t0).count();
    oursMs += std::chrono::duration<double, std::milli>(t2 - t1).count();

    rs2::video_frame theirs = aligned.get_color_frame();
    ASSERT_EQ(theirs.get_width(), w);
    const auto *a = static_cast<const uint8_t *>(theirs.get_data());
    const uint8_t *b = ours.data();
    for (int p = 0; p < w * h; ++p) {
      const uint8_t *pa = a + p * 3, *pb = b + p * 3;
      const bool validA = pa[0] | pa[1] | pa[2];
      const bool validB = pb[0] | pb[1] | pb[2];
      ++total;
      agreeOnValid += validA == validB;
      if (validA && validB) {
        ++both;
        close += std::abs(pa[0] - pb[0]) <= 40 &&
                 std::abs(pa[1] - pb[1]) <= 40 && std::abs(pa[2] - pb[2]) <= 40;
      }
    }
  }
  pipeline.stop();

  std::cout << "rs2::align " << alignMs / 30 << " ms, ours " << oursMs / 30
            << " ms (incl. depth to metres); same colour "
            << 100.0 * close / both << "%, same coverage "
            << 100.0 * agreeOnValid / total << "%\n";
  // Edges differ: librealsense fills each depth pixel's footprint, ours its
  // centre. Everywhere else it is the same pixel.
  EXPECT_GT(static_cast<double>(close) / both, 0.95);
  EXPECT_GT(static_cast<double>(agreeOnValid) / total, 0.95);
  EXPECT_LT(oursMs, alignMs);
}

TEST_F(RealsenseTest, DeclaresItsSensorsFromItsSettings) {
  // Colour and depth by default, before anything streams.
  EXPECT_EQ(device->getSensorListStr(PhCameraSensor::kKind), "Color");
  EXPECT_EQ(device->getSensorListStr(PhDepthSensor::kKind), "Depth");
  device->setInfrared(true);
  device->setImu(true);
  EXPECT_EQ(device->getSensorListStr(PhCameraSensor::kKind),
            "Color\nInfrared 1\nInfrared 2");
  EXPECT_TRUE(device->find<PhImuSensor>("IMU"));
  device->setColor(false);
  EXPECT_EQ(device->getSensorListStr(PhCameraSensor::kKind),
            "Infrared 1\nInfrared 2");
  std::cout << "cameras: " << device->getDeviceListStr() << "\n";
}

TEST_F(RealsenseTest, StreamsDepthInMetresWithRegisteredColour) {
  device->enable();
  auto depthSensor = device->find<PhDepthSensor>();
  auto colorSensor = device->find<PhCameraSensor>("Color");
  ASSERT_TRUE(frameAfter(depthSensor, 0));
  EXPECT_TRUE(device->isStreaming());
  EXPECT_NE(device->getDeviceName().find("RealSense"), std::string::npos);
  auto frame = frameAfter(depthSensor, depthSensor->frameCount() + 30);
  ASSERT_TRUE(frame);

  ASSERT_TRUE(frame->depth);
  EXPECT_EQ(frame->depth->format(), PhPixelFormat::R32F);
  EXPECT_TRUE(frame->intrinsics.isValid());
  EXPECT_NE(frame->stamp.deviceTimeNs, 0);

  // Whatever the camera is pointed at, most of what it sees is within its
  // working range, in metres -- not millimetres, not raw units.
  const auto *values = reinterpret_cast<const float *>(frame->depth->data());
  const size_t count =
      static_cast<size_t>(frame->depth->width()) * frame->depth->height();
  std::vector<float> valid;
  for (size_t i = 0; i < count; ++i)
    if (values[i] > 0.0f)
      valid.push_back(values[i]);
  ASSERT_GT(valid.size(), count / 10)
      << "almost no depth: is the lens covered?";
  std::nth_element(valid.begin(), valid.begin() + valid.size() / 2,
                   valid.end());
  const float median = valid[valid.size() / 2];
  EXPECT_GT(median, 0.1f);
  EXPECT_LT(median, 10.0f);
  std::cout << "depth " << frame->depth->width() << "x"
            << frame->depth->height() << ", median " << median << " m, "
            << (100 * valid.size() / count) << "% valid\n";

  // Colour registered to depth rides along, on the depth grid.
  ASSERT_TRUE(frame->color);
  EXPECT_EQ(frame->color->width(), frame->depth->width());
  EXPECT_EQ(frame->color->format(), PhPixelFormat::RGB8);

  // The Color sensor keeps the camera's own picture, and sits a few
  // centimetres along the baseline from depth, the device's frame.
  auto color = frameAfter(colorSensor, 0);
  ASSERT_TRUE(color);
  EXPECT_EQ(color->image->format(), PhPixelFormat::RGB8);
  EXPECT_TRUE(depthSensor->toDevice().isIdentity(1e-6f));
  const float baseline = std::abs(colorSensor->toDevice()(0, 3));
  EXPECT_GT(baseline, 0.005f);
  EXPECT_LT(baseline, 0.1f);

  snapshot(color->image, "realsense_color.png");
  snapshot(PhDepthOps::colorizeDepth(*frame->depth, 0.2f, 4.0f),
           "realsense_depth.png");
  snapshot(frame->color, "realsense_color_on_depth.png");

  device->disable();
  EXPECT_FALSE(device->isStreaming());
}

TEST_F(RealsenseTest, AlignsDepthOntoTheColourGrid) {
  device->setAlignDepthToColor(true);
  device->enable();
  auto frame = frameAfter(device->find<PhDepthSensor>(), 10);
  auto color = device->find<PhCameraSensor>("Color")->latest();
  ASSERT_TRUE(frame);
  ASSERT_TRUE(color);
  EXPECT_EQ(frame->depth->width(), color->image->width());
  EXPECT_EQ(frame->depth->height(), color->image->height());
  EXPECT_EQ(frame->intrinsics, color->intrinsics);
  // In the colour camera's frame now.
  EXPECT_FALSE(device->find<PhDepthSensor>()->toDevice().isIdentity(1e-6f));
}

TEST_F(RealsenseTest, OffersTheModesTheCameraHas) {
  const std::string depthModes = device->getDepthModeListStr();
  const std::string colorModes = device->getColorModeListStr();
  std::cout << "depth modes:\n"
            << depthModes << "\ncolour modes:\n"
            << colorModes << "\n";
  // The camera's own default first, stored as empty.
  EXPECT_EQ(depthModes.rfind("\tCamera default", 0), 0u);
  EXPECT_NE(depthModes.find("\n848x480@30\t848 x 480  30 fps"),
            std::string::npos);
  EXPECT_NE(depthModes.find("\n640x480@30\t"), std::string::npos);
  EXPECT_NE(colorModes.find("\n1280x720@30\t"), std::string::npos);
  // Biggest first.
  EXPECT_LT(depthModes.find("848x480@30"), depthModes.find("640x480@30"));

  // What is set is what reads back; anything else is the default.
  device->setDepthMode("640x480@15");
  EXPECT_EQ(device->getDepthMode(), "640x480@15");
  device->setDepthMode("not a mode");
  EXPECT_EQ(device->getDepthMode(), "");

  // A mode this camera cannot run stays listed, marked, so it is not lost.
  device->setColorMode("7x7@1");
  EXPECT_NE(device->getColorModeListStr().find("\n7x7@1\t7 x 7  1 fps "
                                               "(not available)"),
            std::string::npos);
}

TEST_F(RealsenseTest, HonoursTheChosenModesAndRestartsOnChange) {
  device->setDepthMode("640x480@30");
  device->setColorMode("640x480@30");
  device->enable();
  auto depth = device->find<PhDepthSensor>();
  auto frame = frameAfter(depth, 0);
  ASSERT_TRUE(frame);
  EXPECT_EQ(frame->depth->width(), 640);
  auto color = frameAfter(device->find<PhCameraSensor>("Color"), 0);
  ASSERT_TRUE(color);
  EXPECT_EQ(color->image->width(), 640);

  // Changed while streaming: the driver restarts with it.
  device->setDepthMode("848x480@30");
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(15);
  while (std::chrono::steady_clock::now() < deadline) {
    auto latest = depth->latest();
    if (latest && latest->depth->width() == 848)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  EXPECT_EQ(depth->latest()->depth->width(), 848);
}

TEST_F(RealsenseTest, ReportsGravityFromTheImu) {
  device->setImu(true);
  device->enable();
  auto imu = device->find<PhImuSensor>();
  ASSERT_TRUE(imu);
  if (!frameAfter(imu, 50))
    GTEST_SKIP() << device->getDeviceName() << " sends no IMU samples";

  // Every sample is kept, and both halves arrive.
  const auto samples = imu->since(0);
  EXPECT_GT(samples.size(), 50u);
  bool sawAccel = false, sawGyro = false;
  for (const auto &sample : samples) {
    sawAccel = sawAccel || sample->hasAccel;
    sawGyro = sawGyro || sample->hasGyro;
  }
  EXPECT_TRUE(sawAccel);
  EXPECT_TRUE(sawGyro);

  const PhVector3f a = imu->latest()->accel;
  // At rest on a desk: gravity, give or take calibration and a nudge.
  EXPECT_NEAR(a.norm(), 9.8f, 1.5f);
  std::cout << "accel (" << a.x() << ", " << a.y() << ", " << a.z()
            << ") |g| = " << a.norm() << ", " << samples.size()
            << " samples kept\n";
}

TEST_F(RealsenseTest, OneCameraIsDrivenByOneAsset) {
  device->enable();
  ASSERT_TRUE(frameAfter(device->find<PhDepthSensor>(), 0));

  auto second = std::make_shared<PhRealsenseDeviceResource>();
  second->setSerial(device->getDeviceListStr().substr(
      0, device->getDeviceListStr().find('\t')));
  second->enable();
  std::this_thread::sleep_for(std::chrono::seconds(2));
  EXPECT_FALSE(second->isStreaming());
  EXPECT_TRUE(device->isStreaming());
  second->disable();
}

TEST_F(RealsenseTest, ChangesSettingsWhileStreaming) {
  device->enable();
  auto depth = device->find<PhDepthSensor>();
  ASSERT_TRUE(frameAfter(depth, 0));
  device->setEmitterEnabled(false);
  device->setLaserPower(100.0f);
  // Applied between frames: the stream carries on.
  ASSERT_TRUE(frameAfter(depth, depth->frameCount() + 10));
  device->setEmitterEnabled(true);
  ASSERT_TRUE(frameAfter(depth, depth->frameCount() + 10));
  EXPECT_TRUE(device->isStreaming());
}

// The engine's consumers, against the real camera.
TEST_F(RealsenseTest, FeedsAMediaPlayerAndTheSensorComponent) {
  // What a Media Player or a Media Texture holds.
  PhMediaPlayback playback;
  playback.setSource(std::shared_ptr<PhResource>(device));
  playback.setActive(true); // the picture in use is the camera in use
  ASSERT_TRUE(frameAfter(device->find<PhCameraSensor>(), 10));
  PhVideoFrame picture = playback.acquire();
  ASSERT_TRUE(picture.isValid());
  EXPECT_EQ(picture.format, PhPixelFormat::RGBA8);
  snapshot(picture.image, "realsense_video_color.png");

  playback.setSensor("Depth");
  ASSERT_TRUE(frameAfter(device->find<PhDepthSensor>(),
                         device->find<PhDepthSensor>()->frameCount()));
  picture = playback.acquire();
  ASSERT_TRUE(picture.isValid());
  snapshot(picture.image, "realsense_video_depth.png");

  PhSensorComponent3d component;
  component.setDevice(std::shared_ptr<PhSensorSourceResource>(device));
  component.setStride(2);
  component.sceneLoad();
  component.sceneUpdateContent();
  EXPECT_GT(component.getPointCount(), 10000u);
  std::cout << "3D view: " << component.getPointCount() << " points\n";
  component.sceneUnload();

  playback.setActive(false);
}
