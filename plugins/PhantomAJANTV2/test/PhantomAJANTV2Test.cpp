#include "PhAjaApi.hpp"
#include "PhAjaCapture.hpp"
#include "PhAjaCaptures.hpp"
#include "PhAjaOutputTarget.hpp"
#include "PhAjaVideoConverter.hpp"

#include <PhEngine.hpp>
#include <gtest/gtest.h>

#include <chrono>
#include <thread>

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
  EXPECT_EQ(phAjaOutputFormatFromString("YUV8"), NTV2_FBF_8BIT_YCBCR);
  // Preserve resources saved before the public option was renamed to YUV8.
  EXPECT_EQ(phAjaOutputFormatFromString("UYVY"), NTV2_FBF_8BIT_YCBCR);
  EXPECT_EQ(phAjaOutputFormatFromString("YUV10"), NTV2_FBF_10BIT_YCBCR);
  EXPECT_EQ(phAjaOutputFormatFromString("Auto"), NTV2_FBF_INVALID);
  EXPECT_EQ(phAjaPixelFormatOptions("no-such-aja-device", NTV2_CHANNEL1),
            "Auto");
}

TEST(PhantomAJANTV2Formats, ConvertsBlackBgraToPackedYuv10) {
  constexpr int width = 6;
  constexpr int height = 1;
  constexpr int stride = 16;
  std::vector<uint8_t> bgra(static_cast<size_t>(width) * height * 4, 0);
  for (size_t alpha = 3; alpha < bgra.size(); alpha += 4)
    bgra[alpha] = 255;

  PhAjaVideoConverter converter;
  ASSERT_TRUE(converter.prepare(width, height, stride, stride,
                                NTV2_FBF_10BIT_YCBCR));
  ASSERT_TRUE(converter.convert(bgra.data()));

  std::vector<UWord> unpacked(static_cast<size_t>(width) * 2);
  UnpackLine_10BitYUVto16BitYUV(converter.data(), unpacked.data(), width);
  for (int pixel = 0; pixel < width; pixel += 2) {
    const size_t sample = static_cast<size_t>(pixel) * 2;
    EXPECT_EQ(unpacked[sample], 512);
    EXPECT_EQ(unpacked[sample + 1], 64);
    EXPECT_EQ(unpacked[sample + 2], 512);
    EXPECT_EQ(unpacked[sample + 3], 64);
  }
}

TEST(PhantomAJANTV2Formats, PadsPackedYuv10RowsToCompleteV210Groups) {
  constexpr int width = 8;
  constexpr int paddedWidth = 12;
  constexpr int stride = 32;
  std::vector<uint8_t> bgra(static_cast<size_t>(width) * 4, 0);
  for (size_t alpha = 3; alpha < bgra.size(); alpha += 4)
    bgra[alpha] = 255;

  PhAjaVideoConverter converter;
  ASSERT_TRUE(converter.prepare(width, 1, stride, stride,
                                NTV2_FBF_10BIT_YCBCR));
  ASSERT_TRUE(converter.convert(bgra.data()));

  std::vector<UWord> unpacked(static_cast<size_t>(paddedWidth) * 2);
  UnpackLine_10BitYUVto16BitYUV(converter.data(), unpacked.data(),
                                paddedWidth);
  for (int pixel = width; pixel < paddedWidth; pixel += 2) {
    const size_t sample = static_cast<size_t>(pixel) * 2;
    EXPECT_EQ(unpacked[sample], 512);
    EXPECT_EQ(unpacked[sample + 1], 64);
    EXPECT_EQ(unpacked[sample + 2], 512);
    EXPECT_EQ(unpacked[sample + 3], 64);
  }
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

TEST_F(PhantomAJANTV2Test, OutputAdvancesPastAutoCirculatePreroll) {
  const auto devices = phAjaOutputDevices();
  if (devices.empty())
    GTEST_SKIP() << "no AJA playback hardware on this machine";

  CNTV2Card card;
  if (!phAjaOpen(devices.front().reference, card))
    GTEST_SKIP() << "could not inspect AJA playback hardware";
  const NTV2VideoFormat format = phAjaChooseVideoFormat(card, 1920, 1080);
  card.Close();
  if (!NTV2_IS_VALID_VIDEO_FORMAT(format))
    GTEST_SKIP() << "device has no 1920x1080 output format";

  const std::string destinations =
      phAjaOutputDestinationOptions(devices.front().reference);
  const std::string destination =
      destinations.find("HDMI") != std::string::npos ? "HDMI" : "Auto";
  PhAjaOutputTarget target(devices.front().reference, 0, destination,
                           phAjaVideoFormatToString(format), "Auto");
  if (!target.open())
    GTEST_SKIP() << "AJA playback hardware is already in use";

  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  EXPECT_GT(target.framesTransferred(), 3u);
  EXPECT_EQ(target.transferFailures(), 0u);
  target.close();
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
