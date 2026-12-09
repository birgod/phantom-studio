#include <PhEngine.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhOutputCompositor.hpp>
#include "PhDeckLinkApi.hpp"
#include "PhDeckLinkCapture.hpp"
#include "PhDeckLinkCaptures.hpp"
#include "PhDeckLinkInputResource.hpp"
#include "PhDeckLinkOutputResource.hpp"
#include "PhDeckLinkOutputTarget.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// Without a card in the machine there is no picture to check, so what these
// pin is the part that must hold on every machine: enumeration answers rather
// than crashes when the driver is absent, and a target that cannot open says so
// instead of half-existing.
//
// The parts that need hardware are written to run when it is there and skip
// when it is not, so the same binary is the check on a machine that has a card.
namespace {

class PhantomDeckLinkTest : public ::testing::Test {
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

bool PhantomDeckLinkTest::_engineReady = false;

} // namespace

// The driver is dlopened by the SDK's dispatch, so a machine without Desktop
// Video reaches this code and must come back empty-handed rather than fall
// over.
TEST_F(PhantomDeckLinkTest, EnumerationSurvivesAMachineWithNoDriver) {
  const auto devices = phDeckLinkDevices();
  for (const auto &device : devices)
    EXPECT_FALSE(device.name.empty()) << "a listed device has to be nameable";
  SUCCEED() << devices.size() << " DeckLink output device(s)";
}

// Naming a device that is not there is a failure to open, not a crash and not a
// silent fallback onto some other card.
TEST_F(PhantomDeckLinkTest, OpeningAnAbsentDeviceFails) {
  PhDeckLinkOutputTarget target("no such DeckLink device", 1920, 1080);
  EXPECT_FALSE(target.open());
}

// A target carries sound: SDI embeds it in the same signal, so the output
// server has to hand it a tap.
TEST_F(PhantomDeckLinkTest, TargetDeclaresItTakesAudio) {
  PhDeckLinkOutputTarget target("", 1920, 1080);
  EXPECT_TRUE(target.caps().acceptsAudio);
  EXPECT_FALSE(target.caps().requiresMainThread)
      << "DeckLink rendering must stay off the editor/main thread";
}

TEST_F(PhantomDeckLinkTest, PropertyChoicesAlwaysHaveSafeAutomaticDefaults) {
  PhDeckLinkOutputResource resource;
  EXPECT_EQ(resource.getDeviceName(), "Auto");
  EXPECT_EQ(resource.getOutputFormat(), "Auto");
  EXPECT_EQ(resource.getPixelFormat(), "Auto");
  EXPECT_EQ(resource.getDeviceOptions().substr(0, 4), "Auto");
  EXPECT_EQ(resource.getOutputFormatOptions().substr(0, 4), "Auto");
  EXPECT_EQ(resource.getPixelFormatOptions().substr(0, 4), "Auto");
}

TEST_F(PhantomDeckLinkTest, PixelFormatNamesRoundTripToTheSdk) {
  EXPECT_EQ(phDeckLinkPixelFormatFromString("Auto"), bmdFormatUnspecified);
  EXPECT_EQ(phDeckLinkPixelFormatFromString("8-bit BGRA"), bmdFormat8BitBGRA);
  EXPECT_EQ(phDeckLinkPixelFormatFromString("8-bit YUV 4:2:2"),
            bmdFormat8BitYUV);
  EXPECT_EQ(phDeckLinkPixelFormatFromString("8-bit RGB 4:4:4"),
            bmdFormat8BitARGB);
  EXPECT_EQ(phDeckLinkPixelFormatFromString("10-bit RGB 4:4:4"),
            bmdFormat10BitRGB);
  EXPECT_EQ(phDeckLinkPixelFormatToString(bmdFormat8BitBGRA), "8-bit BGRA");
  EXPECT_EQ(phDeckLinkPixelFormatToString(bmdFormat8BitYUV), "8-bit YUV 4:2:2");
  EXPECT_EQ(phDeckLinkPixelFormatToString(bmdFormat8BitARGB),
            "8-bit RGB 4:4:4");
  EXPECT_EQ(phDeckLinkPixelFormatToString(bmdFormat10BitRGB),
            "10-bit RGB 4:4:4");
  // What an HDR output forces, by that name.
  EXPECT_EQ(phDeckLinkPixelFormatFromString("10-bit YUV 4:2:2"),
            bmdFormat10BitYUV);
  EXPECT_EQ(phDeckLinkPixelFormatToString(bmdFormat10BitYUV),
            "10-bit YUV 4:2:2");
}

namespace {

template <typename Value>
std::optional<Value> findMetadata(
    const std::vector<std::pair<BMDDeckLinkFrameMetadataID, Value>> &values,
    BMDDeckLinkFrameMetadataID id) {
  for (const auto &[key, value] : values)
    if (key == id)
      return value;
  return std::nullopt;
}

} // namespace

// What every HDR frame is stamped with: the card's driver turns it into the
// VPID and HDMI's InfoFrame, so a wrong number here is a wrong picture there.
TEST_F(PhantomDeckLinkTest, HdrFramesSayWhatTheyCarry) {
  const PhColorSpace pq = phOutputColorSpace(PhOutputColor::Pq);
  const auto defaults = phDeckLinkHdrMetadata(pq, PhHdrMetadata{});
  EXPECT_EQ(findMetadata(defaults.ints, bmdDeckLinkFrameMetadataColorspace),
            int64_t{bmdColorspaceRec2020});
  EXPECT_EQ(findMetadata(defaults.ints,
                         bmdDeckLinkFrameMetadataHDRElectroOpticalTransferFunc),
            int64_t{2});
  const std::array<std::pair<BMDDeckLinkFrameMetadataID, double>, 12> bt2020{
      {{bmdDeckLinkFrameMetadataHDRDisplayPrimariesRedX, 0.708},
       {bmdDeckLinkFrameMetadataHDRDisplayPrimariesRedY, 0.292},
       {bmdDeckLinkFrameMetadataHDRDisplayPrimariesGreenX, 0.170},
       {bmdDeckLinkFrameMetadataHDRDisplayPrimariesGreenY, 0.797},
       {bmdDeckLinkFrameMetadataHDRDisplayPrimariesBlueX, 0.131},
       {bmdDeckLinkFrameMetadataHDRDisplayPrimariesBlueY, 0.046},
       {bmdDeckLinkFrameMetadataHDRWhitePointX, 0.3127},
       {bmdDeckLinkFrameMetadataHDRWhitePointY, 0.3290},
       {bmdDeckLinkFrameMetadataHDRMaxDisplayMasteringLuminance, 1000.0},
       {bmdDeckLinkFrameMetadataHDRMinDisplayMasteringLuminance, 0.0001},
       {bmdDeckLinkFrameMetadataHDRMaximumContentLightLevel, 0.0},
       {bmdDeckLinkFrameMetadataHDRMaximumFrameAverageLightLevel, 0.0}}};
  EXPECT_EQ(defaults.floats.size(), bt2020.size());
  for (const auto &[id, expected] : bt2020) {
    const auto actual = findMetadata(defaults.floats, id);
    ASSERT_TRUE(actual) << id;
    EXPECT_NEAR(*actual, expected, 1e-6) << id;
  }

  PhHdrMetadata graded;
  graded.masteringDisplay = PhHdrMasteringDisplay::P3D65;
  graded.maxMasteringLuminance = 4000.0f;
  graded.minMasteringLuminance = 0.005f;
  graded.maxContentLightLevel = 1200.0f;
  graded.maxFrameAverageLightLevel = 400.0f;
  const auto hlg =
      phDeckLinkHdrMetadata(phOutputColorSpace(PhOutputColor::Hlg), graded);
  EXPECT_EQ(findMetadata(hlg.ints,
                         bmdDeckLinkFrameMetadataHDRElectroOpticalTransferFunc),
            int64_t{3});
  const std::array<std::pair<BMDDeckLinkFrameMetadataID, double>, 8> p3{
      {{bmdDeckLinkFrameMetadataHDRDisplayPrimariesRedX, 0.680},
       {bmdDeckLinkFrameMetadataHDRDisplayPrimariesGreenY, 0.690},
       {bmdDeckLinkFrameMetadataHDRDisplayPrimariesBlueX, 0.150},
       {bmdDeckLinkFrameMetadataHDRWhitePointX, 0.3127},
       {bmdDeckLinkFrameMetadataHDRMaxDisplayMasteringLuminance, 4000.0},
       {bmdDeckLinkFrameMetadataHDRMinDisplayMasteringLuminance, 0.005},
       {bmdDeckLinkFrameMetadataHDRMaximumContentLightLevel, 1200.0},
       {bmdDeckLinkFrameMetadataHDRMaximumFrameAverageLightLevel, 400.0}}};
  for (const auto &[id, expected] : p3) {
    const auto actual = findMetadata(hlg.floats, id);
    ASSERT_TRUE(actual) << id;
    EXPECT_NEAR(*actual, expected, 1e-6) << id;
  }
}

TEST_F(PhantomDeckLinkTest, R210VideoRangeConvertsToBgra) {
  const auto appendR210 = [](std::array<uint8_t, 8> &bytes, size_t offset,
                             uint32_t red, uint32_t green, uint32_t blue) {
    const uint32_t packed = (red << 20) | (green << 10) | blue;
    bytes[offset] = static_cast<uint8_t>(packed >> 24);
    bytes[offset + 1] = static_cast<uint8_t>(packed >> 16);
    bytes[offset + 2] = static_cast<uint8_t>(packed >> 8);
    bytes[offset + 3] = static_cast<uint8_t>(packed);
  };
  std::array<uint8_t, 8> r210{};
  appendR210(r210, 0, 940, 64, 64);
  appendR210(r210, 4, 64, 940, 940);
  std::array<uint8_t, 8> bgra{};

  ASSERT_TRUE(phDeckLinkConvertR210ToBgra(r210.data(), 8, 2, 1, bgra.data()));
  EXPECT_EQ(bgra, (std::array<uint8_t, 8>{0, 0, 255, 255, 255, 255, 0, 255}));
}

// The output format is now authoritative: its SDK mode supplies both the
// raster and timing, rather than retaining an independently editable size.
TEST_F(PhantomDeckLinkTest, SelectedOutputFormatSuppliesItsResolution) {
  const auto devices = phDeckLinkDevices();
  if (devices.empty())
    GTEST_SKIP() << "no DeckLink hardware on this machine";
  const auto modes = phDeckLinkOutputModes(devices.front().name);
  ASSERT_FALSE(modes.empty());

  PhDeckLinkOutputResource resource;
  resource.setDeviceName(devices.front().name);
  resource.setOutputFormat(modes.front().name);
  EXPECT_EQ(resource.defaultResolution(),
            PhVector2i(modes.front().width, modes.front().height));
}

// With a card present, opening it must settle on a real mode and say which.
TEST_F(PhantomDeckLinkTest, OpensTheFirstDeviceWhenOneIsFitted) {
  const auto devices = phDeckLinkDevices();
  if (devices.empty())
    GTEST_SKIP() << "no DeckLink hardware on this machine";

  PhDeckLinkOutputTarget target("", 1920, 1080);
  ASSERT_TRUE(target.open());
  EXPECT_NE(target.describe().find(devices.front().name), std::string::npos)
      << "the description names the card it opened";
  target.close();
}

// Capture enumeration asks a different question than playback enumeration:
// capture-only and playback-only cards both exist, so a device having one
// interface says nothing about the other.
TEST_F(PhantomDeckLinkTest, InputEnumerationSurvivesAMachineWithNoDriver) {
  const auto devices = phDeckLinkInputDevices();
  for (const auto &device : devices)
    EXPECT_FALSE(device.name.empty()) << "a listed device has to be nameable";
  SUCCEED() << devices.size() << " DeckLink input device(s)";
}

TEST_F(PhantomDeckLinkTest, InputPropertiesHaveSafeAutomaticDefaults) {
  PhDeckLinkInputResource resource;
  EXPECT_EQ(resource.getDeviceName(), "Auto");
  EXPECT_EQ(resource.getInputConnection(), "Auto");
  EXPECT_EQ(resource.getInputFormat(), "Auto");
  EXPECT_EQ(resource.getPixelFormat(), "Auto");
  EXPECT_EQ(resource.getDeviceOptions().substr(0, 4), "Auto");
  EXPECT_EQ(resource.getInputConnectionOptions().substr(0, 4), "Auto");
  EXPECT_EQ(resource.getInputFormatOptions().substr(0, 4), "Auto");
  EXPECT_EQ(resource.getPixelFormatOptions().substr(0, 4), "Auto");
}

TEST_F(PhantomDeckLinkTest, InputConnectionNamesRoundTripToTheSdk) {
  EXPECT_EQ(phDeckLinkInputConnectionFromString("Auto"),
            bmdVideoConnectionUnspecified);
  EXPECT_EQ(phDeckLinkInputConnectionFromString("HDMI"),
            bmdVideoConnectionHDMI);
  EXPECT_EQ(phDeckLinkInputConnectionFromString("SDI"), bmdVideoConnectionSDI);
  EXPECT_EQ(phDeckLinkInputConnectionToString(bmdVideoConnectionHDMI), "HDMI");
}

TEST_F(PhantomDeckLinkTest, InputConnectionChoicesComeFromTheSelectedCard) {
  const auto devices = phDeckLinkInputDevices();
  if (devices.empty())
    GTEST_SKIP() << "no DeckLink capture hardware on this machine";
  const auto connections = phDeckLinkInputConnections(devices.front().name);
  ASSERT_FALSE(connections.empty());
  if (devices.front().name == "DeckLink HD Extreme 3D+")
    EXPECT_NE(std::find_if(connections.begin(), connections.end(),
                           [](const auto &connection) {
                             return connection.connection ==
                                    bmdVideoConnectionHDMI;
                           }),
              connections.end());

  PhDeckLinkInputResource resource;
  resource.setDeviceName(devices.front().name);
  EXPECT_NE(resource.getInputConnectionOptions().find(connections.front().name),
            std::string::npos);
}

TEST_F(PhantomDeckLinkTest, ReportsCurrentHardwareInputStatus) {
  const auto devices = phDeckLinkInputDevices();
  if (devices.empty())
    GTEST_SKIP() << "No DeckLink input is fitted";
  auto *status = static_cast<IDeckLinkStatus *>(
      phDeckLinkOpen(IID_IDeckLinkStatus, devices.front().name));
  ASSERT_NE(status, nullptr);

  PhDeckLinkBool locked = false;
  int64_t detectedMode = 0;
  int64_t currentMode = 0;
  int64_t detectedFlags = 0;
  int64_t currentPixelFormat = 0;
  const HRESULT lockedResult =
      status->GetFlag(bmdDeckLinkStatusVideoInputSignalLocked, &locked);
  status->GetInt(bmdDeckLinkStatusDetectedVideoInputMode, &detectedMode);
  status->GetInt(bmdDeckLinkStatusCurrentVideoInputMode, &currentMode);
  status->GetInt(bmdDeckLinkStatusDetectedVideoInputFormatFlags,
                 &detectedFlags);
  status->GetInt(bmdDeckLinkStatusCurrentVideoInputPixelFormat,
                 &currentPixelFormat);
  std::cout << "DeckLink input status: locked="
            << (lockedResult == S_OK ? (locked ? "true" : "false")
                                     : "unavailable")
            << ", detectedMode=0x" << std::hex << detectedMode
            << ", currentMode=0x" << currentMode << ", detectedFlags=0x"
            << detectedFlags << ", currentPixelFormat=0x" << currentPixelFormat
            << std::dec << std::endl;
  phDeckLinkRelease(status);
}

TEST_F(PhantomDeckLinkTest, InputFormatChoicesComeFromTheSelectedCard) {
  const auto devices = phDeckLinkInputDevices();
  if (devices.empty())
    GTEST_SKIP() << "no DeckLink capture hardware on this machine";
  const auto modes = phDeckLinkInputModes(devices.front().name);
  ASSERT_FALSE(modes.empty());

  PhDeckLinkInputResource resource;
  resource.setDeviceName(devices.front().name);
  resource.setInputFormat(modes.front().name);
  EXPECT_NE(resource.getInputFormatOptions().find(modes.front().name),
            std::string::npos);
  const std::string expectedPixel =
      modes.front().supportsBgra   ? "8-bit BGRA"
      : modes.front().supportsYuv8 ? "8-bit YUV 4:2:2"
      : modes.front().supportsRgb8 ? "8-bit RGB 4:4:4"
                                   : "10-bit RGB 4:4:4";
  EXPECT_NE(resource.getPixelFormatOptions().find(expectedPixel),
            std::string::npos);
}

TEST_F(PhantomDeckLinkTest, ExplicitInputModeAndPixelFormatCanOpen) {
  const auto devices = phDeckLinkInputDevices();
  if (devices.empty())
    GTEST_SKIP() << "no DeckLink capture hardware on this machine";
  const auto modes = phDeckLinkInputModes(devices.front().name);
  ASSERT_FALSE(modes.empty());
  const auto selected =
      std::find_if(modes.begin(), modes.end(), [](const auto &mode) {
        return mode.mode == bmdModeHD1080i50;
      });
  const auto &mode = selected != modes.end() ? *selected : modes.front();
  const std::string pixelFormat = mode.supportsBgra   ? "8-bit BGRA"
                                  : mode.supportsYuv8 ? "8-bit YUV 4:2:2"
                                  : mode.supportsRgb8 ? "8-bit RGB 4:4:4"
                                                      : "10-bit RGB 4:4:4";

  PhDeckLinkCapture capture;
  capture.setDeviceName(devices.front().name);
  capture.setInputFormat(mode.name);
  capture.setPixelFormat(pixelFormat);
  ASSERT_TRUE(capture.open());
  EXPECT_TRUE(capture.isCapturing());
  EXPECT_EQ(capture.inputFormat(), mode.name);
  EXPECT_EQ(capture.pixelFormat(), pixelFormat);
  EXPECT_EQ(capture.describeSignal(), mode.name);
  capture.close();
}

TEST_F(PhantomDeckLinkTest, Explicit1080p60InputCanOpenWhenAdvertised) {
  const auto devices = phDeckLinkDevices(IID_IDeckLinkInput);
  if (devices.empty())
    GTEST_SKIP() << "No DeckLink input is fitted";

  const auto connections = phDeckLinkInputConnections(devices.front().name);
  const auto hdmi = std::find_if(
      connections.begin(), connections.end(), [](const auto &connection) {
        return connection.connection == bmdVideoConnectionHDMI;
      });
  if (hdmi == connections.end())
    GTEST_SKIP() << "The fitted input has no HDMI connector";

  const auto modes = phDeckLinkInputModes(devices.front().name, hdmi->name);
  const auto selected =
      std::find_if(modes.begin(), modes.end(),
                   [](const auto &mode) { return mode.name == "1080p60"; });
  if (selected == modes.end())
    GTEST_SKIP() << "The fitted input does not advertise 1080p60";

  PhDeckLinkCapture capture;
  capture.setDeviceName(devices.front().name);
  capture.setInputConnection(hdmi->name);
  capture.setInputFormat(selected->name);
  capture.setPixelFormat("Auto");
  ASSERT_TRUE(capture.open());
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (capture.frameCount() == 0 &&
         std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  if (capture.frameCount() == 0)
    GTEST_SKIP() << "No 1080p60 input signal is currently connected";
  EXPECT_TRUE(capture.acquireFrame().isValid());

  auto *status = static_cast<IDeckLinkStatus *>(
      phDeckLinkOpen(IID_IDeckLinkStatus, devices.front().name));
  ASSERT_NE(status, nullptr);
  PhDeckLinkBool signalLocked = false;
  const auto lockDeadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < lockDeadline) {
    if (status->GetFlag(bmdDeckLinkStatusVideoInputSignalLocked,
                        &signalLocked) == S_OK &&
        signalLocked)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  std::cout << "1080p60 HDMI signal locked after capture start: "
            << (signalLocked ? "true" : "false") << std::endl;
  phDeckLinkRelease(status);

  const PhVideoFrame frame = capture.acquireFrame();
  uint8_t sampledMax = 0;
  if (frame.isValid() && frame.planeData[0]) {
    const size_t pixelCount = static_cast<size_t>(frame.width) * frame.height;
    for (size_t pixel = 0; pixel < pixelCount; pixel += 256)
      for (size_t channel = 0; channel < 3; ++channel)
        sampledMax =
            std::max(sampledMax, frame.planeData[0][pixel * 4 + channel]);
  }
  std::cout << "Latest sampled RGB maximum: "
            << static_cast<unsigned>(sampledMax) << std::endl;
}

TEST_F(PhantomDeckLinkTest, AdvertisedRgb1080p60FormatsKeepProducingFrames) {
  const auto devices = phDeckLinkDevices(IID_IDeckLinkInput);
  if (devices.empty())
    GTEST_SKIP() << "No DeckLink input is fitted";

  const auto modes = phDeckLinkInputModes(devices.front().name, "HDMI");
  const auto selected =
      std::find_if(modes.begin(), modes.end(),
                   [](const auto &mode) { return mode.name == "1080p60"; });
  if (selected == modes.end())
    GTEST_SKIP() << "The fitted HDMI input does not advertise 1080p60";

  std::vector<std::string> formats;
  if (selected->supportsRgb8)
    formats.emplace_back("8-bit RGB 4:4:4");
  if (selected->supportsRgb10)
    formats.emplace_back("10-bit RGB 4:4:4");
  if (formats.empty())
    GTEST_SKIP() << "The fitted HDMI input advertises no RGB capture format";

  for (const auto &format : formats) {
    PhDeckLinkCapture capture;
    capture.setDeviceName(devices.front().name);
    capture.setInputConnection("HDMI");
    capture.setInputFormat(selected->name);
    capture.setPixelFormat(format);
    ASSERT_TRUE(capture.open()) << format;

    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (capture.frameCount() < 2 &&
           std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    EXPECT_GE(capture.frameCount(), 2u) << format;
    EXPECT_TRUE(capture.acquireFrame().isValid()) << format;
    capture.close();
  }
}

TEST_F(PhantomDeckLinkTest, AutomaticHdmiInputDetectsAConnectedSignal) {
  const auto devices = phDeckLinkDevices(IID_IDeckLinkInput);
  if (devices.empty())
    GTEST_SKIP() << "No DeckLink input is fitted";
  const auto connections = phDeckLinkInputConnections(devices.front().name);
  const auto hdmi = std::find_if(
      connections.begin(), connections.end(), [](const auto &connection) {
        return connection.connection == bmdVideoConnectionHDMI;
      });
  if (hdmi == connections.end())
    GTEST_SKIP() << "The fitted input has no HDMI connector";

  PhDeckLinkCapture capture;
  capture.setDeviceName(devices.front().name);
  capture.setInputConnection(hdmi->name);
  capture.setInputFormat("Auto");
  capture.setPixelFormat("Auto");
  ASSERT_TRUE(capture.open());
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (capture.frameCount() == 0 &&
         std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  if (capture.frameCount() == 0)
    GTEST_SKIP() << "No HDMI input signal was detected";
  EXPECT_TRUE(capture.acquireFrame().isValid());
}

TEST_F(PhantomDeckLinkTest,
       ASharedCaptureIsReconfiguredInsteadOfOpeningTheCardTwice) {
  const auto devices = phDeckLinkDevices(IID_IDeckLinkInput);
  if (devices.empty())
    GTEST_SKIP() << "No DeckLink input is fitted";

  const auto modes = phDeckLinkInputModes(devices.front().name);
  const auto selected =
      std::find_if(modes.begin(), modes.end(),
                   [](const auto &mode) { return mode.name == "1080p60"; });
  if (selected == modes.end())
    GTEST_SKIP() << "The fitted input does not advertise 1080p60";

  auto original = PhDeckLinkCaptures::acquire(devices.front().name);
  ASSERT_NE(original, nullptr);
  auto consumerStillHoldingOriginal = original;

  auto reconfigured =
      PhDeckLinkCaptures::acquire(devices.front().name, selected->name, "Auto");
  ASSERT_NE(reconfigured, nullptr);
  EXPECT_EQ(reconfigured, consumerStillHoldingOriginal);
  EXPECT_EQ(reconfigured->inputFormat(), selected->name);
  EXPECT_TRUE(reconfigured->isCapturing());
}

// A card that is not there is a failure to open, not a crash -- and the
// registry must report it as nothing rather than hand back a dead capture.
TEST_F(PhantomDeckLinkTest, AcquiringAnAbsentCaptureYieldsNothing) {
  EXPECT_EQ(PhDeckLinkCaptures::acquire("no such DeckLink device"), nullptr);
}

// Two holders of one card get one capture: a capture device is exclusive, so
// opening it twice would fail or steal it from whoever had it.
TEST_F(PhantomDeckLinkTest, OneCardIsCapturedOnce) {
  const auto devices = phDeckLinkInputDevices();
  if (devices.empty())
    GTEST_SKIP() << "no DeckLink capture hardware on this machine";

  auto first = PhDeckLinkCaptures::acquire(devices.front().name);
  ASSERT_NE(first, nullptr);
  auto second = PhDeckLinkCaptures::acquire(devices.front().name);
  EXPECT_EQ(first, second) << "the second holder must share the first capture";

  first.reset();
  second.reset();
  PhDeckLinkCaptures::collect();
}

// Scheduled playback means the card asks for frames rather than being handed
// them, which is the difference between `providesClock` being a comment and
// being true. Nothing here looks at the SDI signal -- what it establishes is
// that the completion callback fires on its own, at about the mode's rate,
// while nothing on this thread is waiting for it.
TEST_F(PhantomDeckLinkTest, TheCardAsksForFramesOnItsOwnClock) {
  const auto devices = phDeckLinkDevices();
  if (devices.empty())
    GTEST_SKIP() << "no DeckLink hardware on this machine";
  const auto modes = phDeckLinkOutputModes(devices.front().name);
  if (modes.empty())
    GTEST_SKIP() << "the DeckLink card reports no output modes";
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    GTEST_SKIP() << "no GPU device";
  auto *device = gs->getDevice();

  // Prefer YUV here so the asynchronous conversion path is exercised on cards
  // that support it. Otherwise this still verifies an explicit BGRA choice.
  auto selected =
      std::find_if(modes.begin(), modes.end(), [](const auto &mode) {
        return mode.width == 1920 && mode.height == 1080 && mode.supportsYuv8;
      });
  if (selected == modes.end())
    selected = std::find_if(modes.begin(), modes.end(),
                            [](const auto &mode) { return mode.supportsYuv8; });
  if (selected == modes.end())
    selected = modes.begin();
  const std::string pixelFormat =
      selected->supportsYuv8 ? "8-bit YUV 4:2:2" : "8-bit BGRA";

  PhDeckLinkOutputTarget target(devices.front().name, selected->name,
                                pixelFormat, selected->width, selected->height);
  ASSERT_TRUE(target.open());
  EXPECT_TRUE(target.caps().providesClock)
      << "the card's clock drives presentation now";

  auto texture = device->newTexture();
  texture->setFormat(PhGpuTextureFormat::BGRA8);
  texture->setSize(static_cast<uint32_t>(selected->width),
                   static_cast<uint32_t>(selected->height));
  texture->setUsage(PhGpuTextureUsage::ColorTarget |
                    PhGpuTextureUsage::Sampler);
  ASSERT_TRUE(texture->create());

  PhOutputCompositor compositor;
  PhOutputFeed layer;
  layer.texture = texture.get();

  // Feed it for a while, the way the output server would.
  const auto begin = std::chrono::steady_clock::now();
  const uint64_t before = target.framesDisplayed();
  const uint64_t lateBefore = target.framesLate();
  while (std::chrono::steady_clock::now() - begin <
         std::chrono::milliseconds(1200)) {
    target.present(compositor, {layer});
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  const uint64_t taken = target.framesDisplayed() - before;
  const uint64_t late = target.framesLate() - lateBefore;

  // Allow the hardware pipeline to consume its preroll, then require at least
  // half of the mode's nominal one-second count. This works for 23.98 through
  // 60 fps instead of baking a 60 fps assumption into the test.
  const double frameRate = static_cast<double>(selected->timeScale) /
                           static_cast<double>(selected->frameDuration);
  const uint64_t minimumFrames = static_cast<uint64_t>(frameRate * 0.6);
  EXPECT_GT(taken, minimumFrames)
      << "the card did not keep asking for frames at " << frameRate << " fps";
  EXPECT_LE(late, 1u) << "scheduled playback reported late/dropped frames";
  EXPECT_GT(target.sourceFramesPrepared(), 2u)
      << "only the first source frame reached the DeckLink staging buffers";
  target.close();
}
