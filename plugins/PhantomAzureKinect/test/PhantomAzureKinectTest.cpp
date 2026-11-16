#include <core/PhImage.hpp>
#include <device/depthcamera/PhDepthCamera.hpp>
#include <os/PhFilePath.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include <PhAzureKinectConvert.hpp>
#include <PhAzureKinectDeviceResource.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <thread>
#include <vector>

#include <gtest/gtest.h>
#include <k4a/k4a.hpp>
#include <k4arecord/record.h>

// Most of what a plugin does needs a camera, and none need be attached here:
// the SDK writes recordings as well as reading them, so a recording made up on
// the spot goes through everything from the SDK's file to the sensors, the
// depth engine included where this machine has OpenGL. With a camera attached,
// it is streamed as well.

namespace {

using namespace std::chrono_literals;
namespace fs = std::filesystem;

constexpr int kColorWidth = 1280;
constexpr int kColorHeight = 720;
constexpr int kDepthWidth = 640;
constexpr int kDepthHeight = 576;
constexpr int kFrameMicroseconds = 33333;
constexpr uint16_t kDepthMillimetres = 1500;
constexpr uint16_t kInfrared = 500;
constexpr uint8_t kBlue = 10, kGreen = 20, kRed = 30;

template <typename Predicate>
bool eventually(Predicate predicate, std::chrono::milliseconds timeout) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (predicate())
      return true;
    std::this_thread::sleep_for(5ms);
  }
  return predicate();
}

std::vector<char> calibrationJson() {
  std::ifstream file(PH_AZURE_KINECT_TEST_CALIBRATION, std::ios::binary);
  return {std::istreambuf_iterator<char>(file),
          std::istreambuf_iterator<char>()};
}

k4a::calibration testCalibration(k4a_depth_mode_t depth,
                                 k4a_color_resolution_t color) {
  std::vector<char> json = calibrationJson();
  json.push_back('\0');
  return k4a::calibration::get_from_raw(json.data(), json.size(), depth, color);
}

k4a::image flatImage(k4a_image_format_t format, int width, int height,
                     int stride, int64_t timeUs, const auto &pixel) {
  k4a::image image = k4a::image::create(format, width, height, stride);
  image.set_timestamp(std::chrono::microseconds(timeUs));
  uint8_t *data = image.get_buffer();
  const auto bytes = sizeof(pixel);
  for (size_t i = 0; i + bytes <= image.get_size(); i += bytes)
    std::memcpy(data + i, &pixel, bytes);
  return image;
}

k4a::image flatColor(int64_t timeUs) {
  const uint8_t bgra[4] = {kBlue, kGreen, kRed, 255};
  return flatImage(K4A_IMAGE_FORMAT_COLOR_BGRA32, kColorWidth, kColorHeight,
                   kColorWidth * 4, timeUs, bgra);
}

k4a::image flatDepth(int64_t timeUs) {
  return flatImage(K4A_IMAGE_FORMAT_DEPTH16, kDepthWidth, kDepthHeight,
                   kDepthWidth * 2, timeUs, kDepthMillimetres);
}

// A short take through the SDK's own recorder, as k4arecorder would make it:
// depth, infrared and colour flat at known values, and two IMU samples a frame.
struct Take {
  static constexpr int kFrames = 6;
  static constexpr int kImuSamples = kFrames * 2;
  fs::path file;

  explicit Take(const fs::path &directory) {
    fs::create_directories(directory);
    file = directory / "take.mkv";

    k4a_device_configuration_t config = K4A_DEVICE_CONFIG_INIT_DISABLE_ALL;
    config.color_format = K4A_IMAGE_FORMAT_COLOR_BGRA32;
    config.color_resolution = K4A_COLOR_RESOLUTION_720P;
    config.depth_mode = K4A_DEPTH_MODE_NFOV_UNBINNED;
    config.camera_fps = K4A_FRAMES_PER_SECOND_30;

    k4a_record_t recording = nullptr;
    EXPECT_TRUE(K4A_SUCCEEDED(
        k4a_record_create(file.string().c_str(), nullptr, config, &recording)));
    const std::vector<char> json = calibrationJson();
    EXPECT_FALSE(json.empty());
    EXPECT_TRUE(K4A_SUCCEEDED(k4a_record_add_attachment(
        recording, "calibration.json",
        reinterpret_cast<const uint8_t *>(json.data()), json.size())));
    EXPECT_TRUE(K4A_SUCCEEDED(k4a_record_add_imu_track(recording)));
    EXPECT_TRUE(K4A_SUCCEEDED(k4a_record_write_header(recording)));

    for (int i = 0; i < kFrames; ++i) {
      const int64_t timeUs = 1000 + int64_t(i) * kFrameMicroseconds;
      k4a::capture capture = k4a::capture::create();
      capture.set_color_image(flatColor(timeUs));
      capture.set_depth_image(flatDepth(timeUs));
      capture.set_ir_image(flatImage(K4A_IMAGE_FORMAT_IR16, kDepthWidth,
                                     kDepthHeight, kDepthWidth * 2, timeUs,
                                     kInfrared));
      EXPECT_TRUE(
          K4A_SUCCEEDED(k4a_record_write_capture(recording, capture.handle())));
      for (int sample = 0; sample < kImuSamples / kFrames; ++sample) {
        k4a_imu_sample_t imu{};
        // In order, and the last at the frame's own time.
        imu.acc_timestamp_usec =
            timeUs - (kImuSamples / kFrames - 1 - sample) * 100;
        imu.gyro_timestamp_usec = imu.acc_timestamp_usec;
        imu.acc_sample.xyz = {0.5f, -9.8f, 0.25f};
        imu.gyro_sample.xyz = {0.125f, 0.0f, -0.5f};
        EXPECT_TRUE(K4A_SUCCEEDED(k4a_record_write_imu_sample(recording, imu)));
      }
    }
    EXPECT_TRUE(K4A_SUCCEEDED(k4a_record_flush(recording)));
    k4a_record_close(recording);
  }
};

class TemporaryDirectory {
public:
  TemporaryDirectory()
      : path(fs::temp_directory_path() /
             ("PhantomAzureKinectTest-" +
              std::to_string(std::chrono::steady_clock::now()
                                 .time_since_epoch()
                                 .count()))) {
    fs::create_directories(path);
  }
  ~TemporaryDirectory() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
  fs::path path;
};

void playOnce(PhAzureKinectDeviceResource &device, const fs::path &file) {
  device.setInput(PhAzureKinectInput::Recording);
  device.setRecordingPath(PhFilePath::toUtf8(file));
  device.setRecordingRepeat(false);
}

bool cameraAttached() { return k4a_device_get_installed_count() > 0; }

// Whether this machine can run the SDK's GPU work at all.
bool depthEngineRuns() {
  k4a::calibration calibration =
      testCalibration(K4A_DEPTH_MODE_NFOV_UNBINNED, K4A_COLOR_RESOLUTION_720P);
  k4a::transformation transformation(calibration);
  k4a::image out =
      k4a::image::create(K4A_IMAGE_FORMAT_COLOR_BGRA32, kDepthWidth,
                         kDepthHeight, kDepthWidth * 4);
  try {
    transformation.color_image_to_depth_camera(flatDepth(0), flatColor(0),
                                               &out);
    return true;
  } catch (const k4a::error &) {
    return false;
  }
}

} // namespace

// ── Modes ──────────────────────────────────────────────────────────────────

TEST(PhantomAzureKinectModes, TheCameraDecidesWhatIsNotAskedFor) {
  const auto choice = PhAzureKinect::chooseStreams(true, {}, true, {});
  EXPECT_EQ(choice.depth, K4A_DEPTH_MODE_NFOV_UNBINNED);
  EXPECT_EQ(choice.color, K4A_COLOR_RESOLUTION_720P);
  EXPECT_EQ(choice.fps, K4A_FRAMES_PER_SECOND_30);
  EXPECT_FALSE(choice.fellBack);
}

TEST(PhantomAzureKinectModes, EveryListedModeCanBeStarted) {
  for (const PhDepthCameraMode &mode : PhAzureKinect::depthModes())
    EXPECT_FALSE(PhAzureKinect::chooseStreams(true, mode, false, {}).fellBack)
        << mode.toString();
  for (const PhDepthCameraMode &mode : PhAzureKinect::colorModes())
    EXPECT_FALSE(PhAzureKinect::chooseStreams(false, {}, true, mode).fellBack)
        << mode.toString();
}

TEST(PhantomAzureKinectModes, WideDepthRunsNoFasterThan15) {
  const std::vector<PhDepthCameraMode> modes = PhAzureKinect::depthModes();
  EXPECT_NE(std::ranges::find(modes, PhDepthCameraMode{1024, 1024, 15}),
            modes.end());
  EXPECT_EQ(std::ranges::find(modes, PhDepthCameraMode{1024, 1024, 30}),
            modes.end());
  const auto choice =
      PhAzureKinect::chooseStreams(true, {1024, 1024, 30}, false, {});
  EXPECT_EQ(choice.depth, K4A_DEPTH_MODE_NFOV_UNBINNED) << "not a mode it has";
  EXPECT_TRUE(choice.fellBack);
}

TEST(PhantomAzureKinectModes, BothStreamsRunAtTheLowerRateAsked) {
  const auto choice = PhAzureKinect::chooseStreams(true, {640, 576, 30}, true,
                                                   {1920, 1080, 15});
  EXPECT_EQ(choice.depth, K4A_DEPTH_MODE_NFOV_UNBINNED);
  EXPECT_EQ(choice.color, K4A_COLOR_RESOLUTION_1080P);
  EXPECT_EQ(choice.fps, K4A_FRAMES_PER_SECOND_15);
  EXPECT_TRUE(choice.fellBack) << "depth was asked for at 30";
}

TEST(PhantomAzureKinectModes, AStreamLeftToTheCameraFollowsTheOtherQuietly) {
  const auto choice =
      PhAzureKinect::chooseStreams(true, {1024, 1024, 15}, true, {});
  EXPECT_EQ(choice.color, K4A_COLOR_RESOLUTION_720P);
  EXPECT_EQ(choice.fps, K4A_FRAMES_PER_SECOND_15);
  EXPECT_FALSE(choice.fellBack);
}

TEST(PhantomAzureKinectModes, TheImuAloneKeepsACameraRunning) {
  const auto choice = PhAzureKinect::chooseStreams(false, {}, false, {});
  EXPECT_EQ(choice.depth, K4A_DEPTH_MODE_NFOV_2X2BINNED);
  EXPECT_EQ(choice.color, K4A_COLOR_RESOLUTION_OFF);
}

TEST(PhantomAzureKinectModes, EveryRangeIsWhereDepthModesAreMeasured) {
  EXPECT_FLOAT_EQ(PhAzureKinect::depthRange(K4A_DEPTH_MODE_NFOV_UNBINNED).max,
                  4.0f);
  EXPECT_FLOAT_EQ(PhAzureKinect::depthRange(K4A_DEPTH_MODE_WFOV_2X2BINNED).min,
                  0.25f);
  EXPECT_FLOAT_EQ(PhAzureKinect::depthRange(K4A_DEPTH_MODE_OFF).max, 0.0f);
}

// ── Calibration ────────────────────────────────────────────────────────────

// The engine's lens is meant to be the SDK's: both through the same point, to
// the same pixel, well off axis where distortion shows.
TEST(PhantomAzureKinectCalibration, IntrinsicsProjectAsTheSdkDoes) {
  const k4a::calibration calibration =
      testCalibration(K4A_DEPTH_MODE_NFOV_UNBINNED, K4A_COLOR_RESOLUTION_720P);
  const PhCameraIntrinsics depth =
      PhAzureKinect::intrinsicsOf(calibration.depth_camera_calibration);
  const PhCameraIntrinsics color =
      PhAzureKinect::intrinsicsOf(calibration.color_camera_calibration);
  EXPECT_EQ(depth.width, kDepthWidth);
  EXPECT_EQ(depth.height, kDepthHeight);
  EXPECT_EQ(color.width, kColorWidth);
  EXPECT_EQ(color.height, kColorHeight);

  const std::vector<PhVector3f> points = {
      {0.0f, 0.0f, 1000.0f},
      {300.0f, -200.0f, 1000.0f},
      {-400.0f, 150.0f, 1000.0f},
      {120.0f, 240.0f, 500.0f},
  };
  const auto check = [&](const PhCameraIntrinsics &ours,
                         k4a_calibration_type_t camera) {
    for (const PhVector3f &point : points) {
      k4a_float2_t theirs{};
      ASSERT_TRUE(calibration.convert_3d_to_2d(
          {point.x(), point.y(), point.z()}, camera, camera, &theirs));
      const PhVector2f pixel = ours.project(point);
      // Tight enough that p1 and p2 the wrong way round would show.
      EXPECT_NEAR(pixel.x(), theirs.xy.x, 0.005f);
      EXPECT_NEAR(pixel.y(), theirs.xy.y, 0.005f);
    }
  };
  check(depth, K4A_CALIBRATION_TYPE_DEPTH);
  check(color, K4A_CALIBRATION_TYPE_COLOR);
}

TEST(PhantomAzureKinectCalibration, ExtrinsicsMoveAPointAsTheSdkDoes) {
  const k4a::calibration calibration =
      testCalibration(K4A_DEPTH_MODE_NFOV_UNBINNED, K4A_COLOR_RESOLUTION_720P);
  const PhMatrix4f colorToDepth = PhAzureKinect::toMatrix(
      calibration
          .extrinsics[K4A_CALIBRATION_TYPE_COLOR][K4A_CALIBRATION_TYPE_DEPTH]);
  k4a_float3_t theirs{};
  theirs = calibration.convert_3d_to_3d({{100.0f, -50.0f, 1000.0f}},
                                        K4A_CALIBRATION_TYPE_COLOR,
                                        K4A_CALIBRATION_TYPE_DEPTH);
  // Metres on our side, millimetres on theirs.
  const auto ours = colorToDepth * PhVector4f(0.1f, -0.05f, 1.0f, 1.0f);
  EXPECT_NEAR(ours(0, 0) * 1000.0f, theirs.xyz.x, 0.01f);
  EXPECT_NEAR(ours(1, 0) * 1000.0f, theirs.xyz.y, 0.01f);
  EXPECT_NEAR(ours(2, 0) * 1000.0f, theirs.xyz.z, 0.01f);
}

// ── The asset ──────────────────────────────────────────────────────────────

TEST(PhantomAzureKinect, ItsSettingsSurviveAnAsset) {
  PhAzureKinectDeviceResource saved;
  saved.setSerial("000123");
  saved.setInfrared(true);
  saved.setDepthMode("512x512@15");
  saved.setRegisterColor(false);
  saved.setInput(PhAzureKinectInput::Recording);
  saved.setRecordingPath("project://take.mkv");
  saved.setRecordingRepeat(false);
  saved.setSyncMode(PhAzureKinectSync::Subordinate);
  saved.setSubordinateDelay(160);
  saved.setStreamingLight(false);
  saved.setAutoExposure(false);
  saved.setExposureTime(8330);
  saved.setPowerline(PhAzureKinectPowerline::Hz50);
  const PhArchive node = PhReflectionArchive::save(&saved, saved.getTypeInfo());
  for (const char *key :
       {"serial", "infrared", "depthMode", "registerColor", "input",
        "recordingPath", "recordingRepeat", "syncMode", "subordinateDelay",
        "streamingLight", "autoExposure", "exposureTime", "powerline"})
    EXPECT_TRUE(node.has(key)) << key;

  PhAzureKinectDeviceResource loaded;
  ASSERT_TRUE(PhReflectionArchive::load(&loaded, loaded.getTypeInfo(), node));
  EXPECT_EQ(loaded.getSerial(), "000123");
  EXPECT_TRUE(loaded.getInfrared());
  EXPECT_EQ(loaded.getDepthMode(), "512x512@15");
  EXPECT_FALSE(loaded.getRegisterColor());
  EXPECT_EQ(loaded.getInput(), PhAzureKinectInput::Recording);
  EXPECT_EQ(loaded.getRecordingPath(), "project://take.mkv");
  EXPECT_FALSE(loaded.getRecordingRepeat());
  EXPECT_EQ(loaded.getSyncMode(), PhAzureKinectSync::Subordinate);
  EXPECT_EQ(loaded.getSubordinateDelay(), 160);
  EXPECT_FALSE(loaded.getStreamingLight());
  EXPECT_FALSE(loaded.getAutoExposure());
  EXPECT_EQ(loaded.getExposureTime(), 8330);
  EXPECT_EQ(loaded.getPowerline(), PhAzureKinectPowerline::Hz50);
}

TEST(PhantomAzureKinect, DeclaresTheSensorsItsSettingsAskFor) {
  PhAzureKinectDeviceResource device;
  EXPECT_TRUE(device.find<PhDepthSensor>("Depth"));
  EXPECT_TRUE(device.find<PhCameraSensor>("Color"));
  EXPECT_FALSE(device.find<PhCameraSensor>("Infrared 1"));
  device.setInfrared(true);
  device.setImu(true);
  EXPECT_TRUE(device.find<PhCameraSensor>("Infrared 1"));
  EXPECT_TRUE(device.find<PhImuSensor>("IMU"));
}

TEST(PhantomAzureKinect, WithoutACameraItWaitsQuietly) {
  if (cameraAttached())
    GTEST_SKIP() << "a camera is attached";
  TemporaryDirectory scratch;
  const fs::path previous = fs::current_path();
  fs::current_path(scratch.path);
  {
    PhAzureKinectDeviceResource device;
    EXPECT_TRUE(device.getDeviceListStr().empty());
    device.enable();
    std::this_thread::sleep_for(300ms);
    EXPECT_FALSE(device.isStreaming());
    EXPECT_EQ(device.getStatus().message, "no camera connected");
    device.disable();
  }
  PhAzureKinectDeviceResource::shutdown();
  EXPECT_TRUE(fs::is_empty(scratch.path)) << "it wrote something here";
  fs::current_path(previous);
}

TEST(PhantomAzureKinect, AMissingRecordingIsNotStreaming) {
  PhAzureKinectDeviceResource device;
  device.setInput(PhAzureKinectInput::Recording);
  device.setRecordingPath("/nonexistent/recording.mkv");
  device.enable();
  std::this_thread::sleep_for(300ms);
  EXPECT_FALSE(device.isStreaming());
  EXPECT_NE(device.getStatus().message.find("does not exist"),
            std::string::npos);
  device.disable();
}

TEST(PhantomAzureKinect, AFileThatIsNoRecordingIsNotStreaming) {
  TemporaryDirectory scratch;
  const fs::path file = scratch.path / "not-a-recording.mkv";
  std::ofstream(file) << "this is no matroska file";
  PhAzureKinectDeviceResource device;
  playOnce(device, file);
  device.enable();
  std::this_thread::sleep_for(300ms);
  EXPECT_FALSE(device.isStreaming());
  EXPECT_NE(device.getStatus().message.find("failed to start"),
            std::string::npos);
  device.disable();
}

// ── A recording, through to the sensors ────────────────────────────────────

TEST(PhantomAzureKinect, PlaysEveryStreamOfARecording) {
  TemporaryDirectory scratch;
  Take take(scratch.path);

  PhAzureKinectDeviceResource device;
  playOnce(device, take.file);
  device.setInfrared(true);
  device.setImu(true);
  device.setRegisterColor(false);
  auto depth = device.find<PhDepthSensor>("Depth");
  auto color = device.find<PhCameraSensor>("Color");
  auto infrared = device.find<PhCameraSensor>("Infrared 1");
  auto imu = device.find<PhImuSensor>("IMU");
  ASSERT_TRUE(depth && color && infrared && imu);

  device.enable();
  ASSERT_TRUE(eventually(
      [&] {
        return device.getStatus().message.find("played to the end") !=
               std::string::npos;
      },
      10s))
      << device.getStatus().message;
  EXPECT_FALSE(device.isStreaming());

  EXPECT_EQ(depth->frameCount(), uint64_t(Take::kFrames));
  EXPECT_EQ(color->frameCount(), uint64_t(Take::kFrames));
  EXPECT_EQ(infrared->frameCount(), uint64_t(Take::kFrames));
  // None lost, none out of its frame: every sample before the last frame's
  // time.
  EXPECT_EQ(imu->frameCount(), uint64_t(Take::kImuSamples));
  EXPECT_EQ(device.find<PhCameraSensor>("Infrared 2")->frameCount(), 0u);

  const auto depthFrame = depth->latest();
  ASSERT_TRUE(depthFrame && depthFrame->depth);
  EXPECT_EQ(depthFrame->depth->format(), PhPixelFormat::R32F);
  EXPECT_EQ(depthFrame->depth->width(), kDepthWidth);
  EXPECT_EQ(depthFrame->depth->height(), kDepthHeight);
  EXPECT_FLOAT_EQ(
      reinterpret_cast<const float *>(depthFrame->depth->data())[100], 1.5f);
  EXPECT_TRUE(depthFrame->intrinsics.isValid());
  EXPECT_EQ(depthFrame->intrinsics.width, kDepthWidth);
  EXPECT_FLOAT_EQ(depthFrame->minRange, 0.5f);
  EXPECT_FLOAT_EQ(depthFrame->maxRange, 4.0f);
  EXPECT_FALSE(depthFrame->color) << "registerColor is off";
  // The last frame's time, in nanoseconds.
  EXPECT_EQ(depthFrame->stamp.deviceTimeNs,
            (1000 + int64_t(Take::kFrames - 1) * kFrameMicroseconds) * 1000);

  const auto colorFrame = color->latest();
  ASSERT_TRUE(colorFrame && colorFrame->image);
  EXPECT_EQ(colorFrame->image->format(), PhPixelFormat::RGB8);
  EXPECT_EQ(colorFrame->image->width(), kColorWidth);
  EXPECT_EQ(colorFrame->image->height(), kColorHeight);
  EXPECT_EQ(colorFrame->image->data()[0], kRed);
  EXPECT_EQ(colorFrame->image->data()[1], kGreen);
  EXPECT_EQ(colorFrame->image->data()[2], kBlue);
  EXPECT_EQ(colorFrame->intrinsics.width, kColorWidth);

  const auto infraredFrame = infrared->latest();
  ASSERT_TRUE(infraredFrame && infraredFrame->image);
  EXPECT_EQ(infraredFrame->image->format(), PhPixelFormat::R8);
  EXPECT_EQ(infraredFrame->image->data()[0], kInfrared * 255 / 1000);

  const auto imuFrame = imu->latest();
  ASSERT_TRUE(imuFrame);
  EXPECT_TRUE(imuFrame->hasAccel);
  EXPECT_TRUE(imuFrame->hasGyro);
  EXPECT_FLOAT_EQ(imuFrame->accel.y(), -9.8f);
  EXPECT_FLOAT_EQ(imuFrame->gyro.z(), -0.5f);

  // The colour camera's place, from the calibration the recording carries.
  const k4a::calibration calibration =
      testCalibration(K4A_DEPTH_MODE_NFOV_UNBINNED, K4A_COLOR_RESOLUTION_720P);
  const PhMatrix4f colorPose = PhAzureKinect::toMatrix(
      calibration
          .extrinsics[K4A_CALIBRATION_TYPE_COLOR][K4A_CALIBRATION_TYPE_DEPTH]);
  EXPECT_TRUE(color->toDevice().isApprox(colorPose));
  EXPECT_TRUE(depth->toDevice().isApprox(PhMatrix4f::Identity()));
  device.disable();
}

TEST(PhantomAzureKinect, ARecordingPlaysAtItsOwnRate) {
  TemporaryDirectory scratch;
  Take take(scratch.path);
  PhAzureKinectDeviceResource device;
  playOnce(device, take.file);
  device.setColor(false);
  auto depth = device.find<PhDepthSensor>("Depth");
  ASSERT_TRUE(depth);

  device.enable();
  ASSERT_TRUE(eventually([&] { return depth->frameCount() >= 1; }, 5s));
  const auto start = std::chrono::steady_clock::now();
  ASSERT_TRUE(eventually(
      [&] { return depth->frameCount() >= uint64_t(Take::kFrames); }, 5s));
  const auto elapsed = std::chrono::steady_clock::now() - start;
  // The SDK would hand all of it over in a moment. Slack for the first frame
  // having been seen late.
  EXPECT_GE(elapsed, std::chrono::microseconds(kFrameMicroseconds) *
                         (Take::kFrames - 3));
  device.disable();
}

TEST(PhantomAzureKinect, ARecordingRepeatsWhenAskedTo) {
  TemporaryDirectory scratch;
  Take take(scratch.path);
  PhAzureKinectDeviceResource device;
  device.setInput(PhAzureKinectInput::Recording);
  device.setRecordingPath(PhFilePath::toUtf8(take.file));
  device.setRecordingRepeat(true);
  device.setColor(false);
  auto depth = device.find<PhDepthSensor>("Depth");
  ASSERT_TRUE(depth);
  device.enable();
  EXPECT_TRUE(eventually(
      [&] { return depth->frameCount() > uint64_t(Take::kFrames) * 2; }, 15s));
  device.disable();
}

// The user's projects are as likely as not under a Japanese name, and the SDK
// opens files with a narrow-character stream.
TEST(PhantomAzureKinect, ARecordingMayHaveAnyNameTheSystemCanSpell) {
  TemporaryDirectory scratch;
  const fs::path directory = scratch.path / fs::path(u8"録画");
  try {
    (void)directory.string();
  } catch (const std::system_error &) {
    GTEST_SKIP() << "this system's code page cannot spell it";
  }
  Take take(directory);
  PhAzureKinectDeviceResource device;
  playOnce(device, take.file);
  device.setColor(false);
  auto depth = device.find<PhDepthSensor>("Depth");
  ASSERT_TRUE(depth);
  device.enable();
  EXPECT_TRUE(eventually([&] { return depth->frameCount() > 0; }, 5s))
      << device.getStatus().message;
  device.disable();
}

// ── The depth engine, on the GPU ───────────────────────────────────────────

TEST(PhantomAzureKinect, RegistersColourOntoDepth) {
  if (!depthEngineRuns())
    GTEST_SKIP() << "the depth engine does not run here (no OpenGL 4.4?)";
  TemporaryDirectory scratch;
  Take take(scratch.path);
  PhAzureKinectDeviceResource device;
  playOnce(device, take.file);
  device.setRegisterColor(true);
  auto depth = device.find<PhDepthSensor>("Depth");
  ASSERT_TRUE(depth);
  device.enable();
  ASSERT_TRUE(eventually(
      [&] {
        return device.getStatus().message.find("played to the end") !=
               std::string::npos;
      },
      15s))
      << device.getStatus().message;

  const auto frame = depth->latest();
  ASSERT_TRUE(frame && frame->depth);
  ASSERT_TRUE(frame->color) << "no colour on the depth frame";
  EXPECT_EQ(frame->color->format(), PhPixelFormat::RGB8);
  EXPECT_EQ(frame->color->width(), frame->depth->width());
  EXPECT_EQ(frame->color->height(), frame->depth->height());
  // A flat wall in flat colour: seen by both cameras it is that colour, and the
  // middle of the depth picture is well within the colour camera's view.
  const uint8_t *middle =
      frame->color->data() +
      (kDepthHeight / 2 * kDepthWidth + kDepthWidth / 2) * 3;
  EXPECT_NEAR(middle[0], kRed, 1);
  EXPECT_NEAR(middle[1], kGreen, 1);
  EXPECT_NEAR(middle[2], kBlue, 1);
  device.disable();
}

TEST(PhantomAzureKinect, AlignsDepthOntoColour) {
  if (!depthEngineRuns())
    GTEST_SKIP() << "the depth engine does not run here (no OpenGL 4.4?)";
  TemporaryDirectory scratch;
  Take take(scratch.path);
  PhAzureKinectDeviceResource device;
  playOnce(device, take.file);
  device.setAlignDepthToColor(true);
  auto depth = device.find<PhDepthSensor>("Depth");
  ASSERT_TRUE(depth);
  device.enable();
  ASSERT_TRUE(eventually(
      [&] {
        return device.getStatus().message.find("played to the end") !=
               std::string::npos;
      },
      15s))
      << device.getStatus().message;

  const auto frame = depth->latest();
  ASSERT_TRUE(frame && frame->depth);
  EXPECT_EQ(frame->depth->width(), kColorWidth);
  EXPECT_EQ(frame->depth->height(), kColorHeight);
  EXPECT_EQ(frame->intrinsics.width, kColorWidth);
  ASSERT_TRUE(frame->color);
  EXPECT_EQ(frame->color->width(), kColorWidth);
  // The wall is about 1.5 m off, as seen from a camera beside the other.
  const float middle = reinterpret_cast<const float *>(
      frame->depth->data())[kColorHeight / 2 * kColorWidth + kColorWidth / 2];
  EXPECT_NEAR(middle, 1.5f, 0.05f);
  // In the colour camera's frame now, so it is placed where that camera is.
  const k4a::calibration calibration =
      testCalibration(K4A_DEPTH_MODE_NFOV_UNBINNED, K4A_COLOR_RESOLUTION_720P);
  EXPECT_TRUE(depth->toDevice().isApprox(PhAzureKinect::toMatrix(
      calibration.extrinsics[K4A_CALIBRATION_TYPE_COLOR]
                            [K4A_CALIBRATION_TYPE_DEPTH])));
  device.disable();
}

// ── A camera, when there is one ────────────────────────────────────────────

TEST(PhantomAzureKinect, StreamsFromACamera) {
  if (!cameraAttached())
    GTEST_SKIP() << "no Azure Kinect attached";
  PhAzureKinectDeviceResource device;
  EXPECT_NE(device.getDepthModeListStr().find("640x576@30"), std::string::npos);
  device.setInfrared(true);
  device.setImu(true);
  auto depth = device.find<PhDepthSensor>("Depth");
  auto imu = device.find<PhImuSensor>("IMU");
  ASSERT_TRUE(depth && imu);
  device.enable();
  ASSERT_TRUE(eventually([&] { return depth->frameCount() > 2; }, 15s))
      << device.getStatus().message;
  EXPECT_TRUE(eventually([&] { return imu->frameCount() > 10; }, 5s));
  const auto frame = depth->latest();
  ASSERT_TRUE(frame && frame->depth);
  EXPECT_EQ(frame->depth->format(), PhPixelFormat::R32F);
  EXPECT_TRUE(frame->intrinsics.isValid());
  EXPECT_EQ(frame->intrinsics.width, frame->depth->width());
  EXPECT_TRUE(device.isStreaming());
  EXPECT_FALSE(device.getDeviceName().empty());
  // Streaming, it is still listed, and listing it does not disturb it.
  EXPECT_FALSE(device.getDeviceListStr().empty());
  const uint64_t before = depth->frameCount();
  EXPECT_TRUE(eventually([&] { return depth->frameCount() > before; }, 2s));
  device.disable();
  EXPECT_FALSE(device.isStreaming());
}
