#include "PhAjaApi.hpp"
#include "PhAjaCapture.hpp"
#include "PhAjaCaptures.hpp"
#include "PhAjaOutputTarget.hpp"

#include <PhEngine.hpp>
#include <gtest/gtest.h>

namespace {

class PhantomAJANTV2Test : public ::testing::Test {
protected:
  static bool _engineReady;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::getInstance().initialize();
  }

  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed";
  }
};

bool PhantomAJANTV2Test::_engineReady = false;

} // namespace

TEST_F(PhantomAJANTV2Test, EnumerationSurvivesAMachineWithNoDriver) {
  const auto devices = phAjaDevices();
  for (const auto &device : devices)
    EXPECT_FALSE(device.reference.empty());
  SUCCEED() << devices.size() << " AJA device(s)";
}

TEST_F(PhantomAJANTV2Test, OpeningAnAbsentOutputFails) {
  PhAjaOutputTarget target("no-such-aja-device", 0, "Auto", "Auto",
                           "Auto");
  EXPECT_FALSE(target.open());
}

TEST_F(PhantomAJANTV2Test, TargetDeclaresHardwareClockAndAudio) {
  PhAjaOutputTarget target("", 0, "Auto", "Auto", "Auto");
  EXPECT_TRUE(target.caps().providesClock);
  EXPECT_TRUE(target.caps().acceptsAudio);
}

TEST(PhantomAJANTV2Formats, OutputFormatNamesRoundTrip) {
  EXPECT_EQ(phAjaOutputFormatFromString("BGRA"), NTV2_FBF_ARGB);
  EXPECT_EQ(phAjaOutputFormatFromString("UYVY"), NTV2_FBF_8BIT_YCBCR);
  EXPECT_EQ(phAjaOutputFormatFromString("Auto"), NTV2_FBF_INVALID);
  EXPECT_EQ(phAjaPixelFormatOptions("no-such-aja-device", NTV2_CHANNEL1),
            "Auto");
}

TEST(PhantomAJANTV2Formats, OutputDestinationNamesRoundTrip) {
  for (int value = 0; value < static_cast<int>(NTV2_NUM_OUTPUTDESTINATIONS);
       ++value) {
    const auto destination = static_cast<NTV2OutputDestination>(value);
    const std::string name = phAjaOutputDestinationToString(destination);
    if (name.empty())
      continue;
    SCOPED_TRACE(name);
    EXPECT_EQ(phAjaOutputDestinationFromString(name), destination);
  }
  EXPECT_EQ(phAjaOutputDestinationFromString("Auto"),
            NTV2_OUTPUTDESTINATION_INVALID);
}

TEST_F(PhantomAJANTV2Test, DeviceOptionsOnlyExposePlaybackHardware) {
  const auto devices = phAjaOutputDevices();
  const std::string options = phAjaOutputDeviceOptions();
  EXPECT_TRUE(options.starts_with("Auto"));
  for (const auto &device : devices) {
    EXPECT_TRUE(device.canPlayback);
    EXPECT_NE(options.find(device.reference), std::string::npos);
  }
}

TEST(PhantomAJANTV2Formats, VideoFormatNamesRoundTrip) {
  for (int value = 0; value < static_cast<int>(NTV2_MAX_NUM_VIDEO_FORMATS);
       ++value) {
    const auto format = static_cast<NTV2VideoFormat>(value);
    if (!NTV2_IS_VALID_VIDEO_FORMAT(format))
      continue;
    const std::string name = phAjaVideoFormatToString(format);
    if (name.empty())
      continue;
    SCOPED_TRACE(name);
    EXPECT_EQ(phAjaVideoFormatFromString(name), format);
  }
  EXPECT_EQ(phAjaVideoFormatFromString("Auto"), NTV2_FORMAT_UNKNOWN);
}

TEST_F(PhantomAJANTV2Test, OneInputChannelIsCapturedOnce) {
  const auto devices = phAjaInputDevices();
  if (devices.empty())
    GTEST_SKIP() << "no AJA capture hardware on this machine";

  auto first = PhAjaCaptures::acquire(devices.front().reference, 0);
  if (!first)
    GTEST_SKIP() << "device has no signal on input 1";
  auto second = PhAjaCaptures::acquire(devices.front().reference, 0);
  EXPECT_EQ(first, second);
  first.reset();
  second.reset();
  PhAjaCaptures::collect();
}
