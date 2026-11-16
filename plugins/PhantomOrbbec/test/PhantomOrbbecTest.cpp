#include <core/PhImage.hpp>
#include <device/depthcamera/PhDepthCamera.hpp>
#include <os/PhFilePath.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include <PhOrbbecDeviceResource.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <thread>

#include <gtest/gtest.h>

// Most of what this plugin does needs a camera. Without one, what is checked
// is everything up to it: the sensors a configuration declares, and the SDK
// itself starting, finding nothing, keeping out of the working directory and
// letting go. With one attached (or a recording named by
// PHANTOM_ORBBEC_RECORDING), frames are checked too.

namespace {

using namespace std::chrono_literals;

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

bool cameraAttached() {
  PhOrbbecDeviceResource probe;
  return !probe.getDeviceListStr().empty();
}

// The depth a camera or a recording hands over, looked at.
void expectDepth(PhOrbbecDeviceResource &device) {
  auto depth = device.find<PhDepthSensor>("Depth");
  ASSERT_TRUE(depth);
  device.enable();
  ASSERT_TRUE(eventually([&] { return depth->frameCount() > 2; }, 10s))
      << "no depth frames";
  auto frame = depth->latest();
  ASSERT_TRUE(frame && frame->depth);
  EXPECT_EQ(frame->depth->format(), PhPixelFormat::R32F);
  EXPECT_TRUE(frame->intrinsics.isValid());
  EXPECT_EQ(frame->intrinsics.width, frame->depth->width());
  // Some reading between 5 cm and 20 m: millimetres turned into metres.
  const auto *values = reinterpret_cast<const float *>(frame->depth->data());
  bool plausible = false;
  for (int i = 0; i < frame->depth->width() * frame->depth->height(); ++i)
    plausible |= values[i] > 0.05f && values[i] < 20.0f;
  EXPECT_TRUE(plausible);
  EXPECT_TRUE(device.isStreaming());
  device.disable();
  EXPECT_FALSE(device.isStreaming());
}

} // namespace

// What the base holds and what the plugin adds, under the keys an asset already
// has: the settings moved to PhDepthCameraResource, and their names did not.
TEST(PhantomOrbbec, ItsSettingsSurviveAnAsset) {
  PhOrbbecDeviceResource saved;
  saved.setSerial("CL123");
  saved.setInfrared(true);
  saved.setDepthMode("640x576@30");
  saved.setRegisterColor(false);
  saved.setInput(PhOrbbecInput::Recording);
  saved.setRecordingPath("project://take.bag");
  saved.setRecordingRepeat(false);
  const PhArchive node = PhReflectionArchive::save(&saved, saved.getTypeInfo());
  for (const char *key : {"serial", "infrared", "depthMode", "registerColor",
                          "input", "recordingPath", "recordingRepeat"})
    EXPECT_TRUE(node.has(key)) << key;

  PhOrbbecDeviceResource loaded;
  ASSERT_TRUE(PhReflectionArchive::load(&loaded, loaded.getTypeInfo(), node));
  EXPECT_EQ(loaded.getSerial(), "CL123");
  EXPECT_TRUE(loaded.getInfrared());
  EXPECT_TRUE(loaded.find<PhCameraSensor>("Infrared 1"));
  EXPECT_EQ(loaded.getDepthMode(), "640x576@30");
  EXPECT_FALSE(loaded.getRegisterColor());
  EXPECT_EQ(loaded.getInput(), PhOrbbecInput::Recording);
  EXPECT_EQ(loaded.getRecordingPath(), "project://take.bag");
  EXPECT_FALSE(loaded.getRecordingRepeat());
}

TEST(PhantomOrbbec, DeclaresTheSensorsItsSettingsAskFor) {
  PhOrbbecDeviceResource device;
  auto depth = device.find<PhDepthSensor>("Depth");
  EXPECT_TRUE(depth);
  EXPECT_TRUE(device.find<PhCameraSensor>("Color"));
  EXPECT_FALSE(device.find<PhCameraSensor>("Infrared 1"));
  EXPECT_FALSE(device.find<PhImuSensor>());

  device.setInfrared(true);
  device.setImu(true);
  EXPECT_TRUE(device.find<PhCameraSensor>("Infrared 1"));
  EXPECT_TRUE(device.find<PhCameraSensor>("Infrared 2"));
  EXPECT_TRUE(device.find<PhImuSensor>("IMU"));
  // Kept across a redeclaration, so whoever holds it keeps receiving.
  EXPECT_EQ(device.find<PhDepthSensor>("Depth"), depth);

  device.setColor(false);
  EXPECT_FALSE(device.find<PhCameraSensor>("Color"));
}

TEST(PhantomOrbbec, ModesReadBackAsWritten) {
  PhOrbbecDeviceResource device;
  device.setDepthMode("640x576@30");
  EXPECT_EQ(device.getDepthMode(), "640x576@30");
  device.setDepthMode("not a mode");
  EXPECT_EQ(device.getDepthMode(), "");
  // Before a camera has streamed, the default and what is chosen.
  device.setColorMode("1280x720@30");
  EXPECT_NE(device.getColorModeListStr().find("1280x720@30\t"),
            std::string::npos);
  EXPECT_EQ(device.getColorModeListStr().rfind("\tCamera default", 0), 0u);
}

TEST(PhantomOrbbec, WithoutACameraItWaitsQuietly) {
  // The SDK writes its log to a "Log" folder in the working directory unless
  // told otherwise -- and decides where when it starts, so it starts here.
  PhOrbbecDeviceResource::shutdown();
  const auto previous = std::filesystem::current_path();
  const auto scratch =
      std::filesystem::temp_directory_path() /
      ("PhantomOrbbecTest-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directories(scratch);
  std::filesystem::current_path(scratch);
  const bool attached = cameraAttached();
  if (!attached) {
    PhOrbbecDeviceResource device;
    device.enable();
    std::this_thread::sleep_for(1500ms);
    EXPECT_FALSE(device.isStreaming());
    device.disable();
  }
  PhOrbbecDeviceResource::shutdown();
  EXPECT_FALSE(std::filesystem::exists(scratch / "Log"));
  std::filesystem::current_path(previous);
  std::filesystem::remove_all(scratch);
  if (attached)
    GTEST_SKIP() << "a camera is attached";
}

TEST(PhantomOrbbec, AMissingRecordingIsNotStreaming) {
  PhOrbbecDeviceResource device;
  device.setInput(PhOrbbecInput::Recording);
  device.setRecordingPath("/nonexistent/recording.bag");
  device.enable();
  std::this_thread::sleep_for(300ms);
  EXPECT_FALSE(device.isStreaming());
  device.disable();
}

TEST(PhantomOrbbec, StreamsDepthFromACamera) {
  if (!cameraAttached())
    GTEST_SKIP() << "no Orbbec camera attached";
  PhOrbbecDeviceResource device;
  expectDepth(device);
  EXPECT_FALSE(device.getDeviceName().empty());
  EXPECT_NE(device.getDepthModeListStr().find('\n'), std::string::npos);
}

TEST(PhantomOrbbec, PlaysARecording) {
  const char *path = std::getenv("PHANTOM_ORBBEC_RECORDING");
  if (!path || !*path)
    GTEST_SKIP() << "PHANTOM_ORBBEC_RECORDING names no recording";
  PhOrbbecDeviceResource device;
  device.setInput(PhOrbbecInput::Recording);
  device.setRecordingPath(path);
  expectDepth(device);
}
