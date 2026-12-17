#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <media/PhMediaService.hpp>
#include <resource/device/PhDeviceResource.hpp>
#include <resource/texture/PhTextureResource.hpp>
#include <scene/composite/components/PhMediaPlayerLayerComponent.hpp>
#include "PhAjaApi.hpp"
#include "PhAjaCapture.hpp"
#include "PhAjaCaptures.hpp"
#include "PhAjaOutputTarget.hpp"
#include "PhAjaVideoConverter.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

class PhantomAJANTV2Test : public ::testing::Test {
protected:
  static bool _engineReady;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }

  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed";
  }
};

bool PhantomAJANTV2Test::_engineReady = false;

struct OpenCaptureResource : public PhDeviceResource {
public:
  explicit OpenCaptureResource(std::shared_ptr<PhAjaCapture> value)
      : capture(std::move(value)) {
    setServices(
        {std::make_shared<PhMediaService>([this] { return openSource(); })});
  }

  std::shared_ptr<PhMediaSource> openSource() { return capture; }

  std::shared_ptr<PhAjaCapture> capture;
};

} // namespace

TEST_F(PhantomAJANTV2Test, EnumerationSurvivesAMachineWithNoDriver) {
  const auto devices = phAjaDevices();
  for (const auto &device : devices)
    EXPECT_FALSE(device.reference.empty());
  SUCCEED() << devices.size() << " AJA device(s)";
}

TEST_F(PhantomAJANTV2Test, OpeningAnAbsentOutputFails) {
  PhAjaOutputTarget target("no-such-aja-device", 0, "Auto", "Auto", "Auto");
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
                                NTV2_FBF_10BIT_YCBCR,
                                phAjaYuvEncoding(NTV2_FORMAT_1080p_5994_A)));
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
  ASSERT_TRUE(converter.prepare(width, 1, stride, stride, NTV2_FBF_10BIT_YCBCR,
                                phAjaYuvEncoding(NTV2_FORMAT_1080p_5994_A)));
  ASSERT_TRUE(converter.convert(bgra.data()));

  std::vector<UWord> unpacked(static_cast<size_t>(paddedWidth) * 2);
  UnpackLine_10BitYUVto16BitYUV(converter.data(), unpacked.data(), paddedWidth);
  for (int pixel = width; pixel < paddedWidth; pixel += 2) {
    const size_t sample = static_cast<size_t>(pixel) * 2;
    EXPECT_EQ(unpacked[sample], 512);
    EXPECT_EQ(unpacked[sample + 1], 64);
    EXPECT_EQ(unpacked[sample + 2], 512);
    EXPECT_EQ(unpacked[sample + 3], 64);
  }
}

// Standard definition is BT.601, everything above BT.709, and an SDI input
// whose VPID says UHDTV is BT.2020; always at video range.
TEST(PhantomAJANTV2Formats, YuvMatrixFollowsTheSignal) {
  EXPECT_EQ(phAjaYuvEncoding(NTV2_FORMAT_525_5994).matrix, PhYuvMatrix::BT601);
  EXPECT_EQ(phAjaYuvEncoding(NTV2_FORMAT_625_5000).matrix, PhYuvMatrix::BT601);
  EXPECT_EQ(phAjaYuvEncoding(NTV2_FORMAT_720p_5994).matrix, PhYuvMatrix::BT709);
  EXPECT_EQ(phAjaYuvEncoding(NTV2_FORMAT_1080p_5994_A).matrix,
            PhYuvMatrix::BT709);
  EXPECT_EQ(phAjaYuvEncoding(NTV2_FORMAT_3840x2160p_5994).matrix,
            PhYuvMatrix::BT709);
  EXPECT_EQ(phAjaYuvEncoding(NTV2_FORMAT_3840x2160p_5994, NTV2_VPID_Color_UHDTV)
                .matrix,
            PhYuvMatrix::BT2020);
  EXPECT_EQ(
      phAjaYuvEncoding(NTV2_FORMAT_1080p_5994_A, NTV2_VPID_Color_Rec709).matrix,
      PhYuvMatrix::BT709);
  // Standard definition carries no colorimetry worth believing.
  EXPECT_EQ(
      phAjaYuvEncoding(NTV2_FORMAT_525_5994, NTV2_VPID_Color_UHDTV).matrix,
      PhYuvMatrix::BT601);
  EXPECT_FALSE(phAjaYuvEncoding(NTV2_FORMAT_1080p_5994_A).fullRange);

  EXPECT_EQ(phAjaCscMatrix(NTV2_FORMAT_525_5994), NTV2_Rec601Matrix);
  EXPECT_EQ(phAjaCscMatrix(NTV2_FORMAT_1080p_5994_A), NTV2_Rec709Matrix);
  EXPECT_EQ(phAjaCscMatrix(NTV2_FORMAT_3840x2160p_5994), NTV2_Rec709Matrix);
}

// HD output is BT.709: the converter writes 709's red, not 601's.
TEST(PhantomAJANTV2Formats, ConvertsHdRedWithBt709) {
  constexpr int width = 8;
  constexpr int stride = width * 2;
  std::vector<uint8_t> bgra(static_cast<size_t>(width) * 4, 0);
  for (size_t pixel = 0; pixel < bgra.size(); pixel += 4) {
    bgra[pixel + 2] = 255; // red
    bgra[pixel + 3] = 255;
  }
  PhAjaVideoConverter converter;
  ASSERT_TRUE(converter.prepare(width, 1, stride, stride, NTV2_FBF_8BIT_YCBCR,
                                phAjaYuvEncoding(NTV2_FORMAT_1080p_5994_A)));
  ASSERT_TRUE(converter.convert(bgra.data()));
  const auto *uyvy = reinterpret_cast<const uint8_t *>(converter.data());
  EXPECT_NEAR(uyvy[0], 102, 1); // Cb
  EXPECT_NEAR(uyvy[1], 63, 1);  // Y
  EXPECT_NEAR(uyvy[2], 240, 1); // Cr
}

// YUV10 carries ten bits of the picture, not eight shifted up: the grey one
// step above black is luma 67, where 8 bits' 17 shifted would be 68.
TEST(PhantomAJANTV2Formats, ConvertsYuv10WithTenBitsOfPrecision) {
  constexpr int width = 6;
  constexpr int stride = 16;
  std::vector<uint8_t> bgra(static_cast<size_t>(width) * 4, 1);
  PhAjaVideoConverter converter;
  ASSERT_TRUE(converter.prepare(width, 1, stride, stride, NTV2_FBF_10BIT_YCBCR,
                                phAjaYuvEncoding(NTV2_FORMAT_1080p_5994_A)));
  ASSERT_TRUE(converter.convert(bgra.data()));
  std::vector<UWord> unpacked(static_cast<size_t>(width) * 2);
  UnpackLine_10BitYUVto16BitYUV(converter.data(), unpacked.data(), width);
  for (int pixel = 0; pixel < width; ++pixel)
    EXPECT_EQ(unpacked[static_cast<size_t>(pixel) * 2 + 1], 67)
        << "pixel " << pixel;
}

// An HDR output's surface is RGB10A2, and its ten bits reach the wire as they
// are, with BT.2020's matrix: PQ's reference white (code 594 of 1023) on all
// three channels is luma 64 + 876 * 594 / 1023, with no chroma. AJA's own
// unpacker reads it back.
TEST(PhantomAJANTV2Formats, ConvertsATenBitSurfaceForHdr) {
  constexpr int width = 6;
  constexpr int stride = 16;
  constexpr uint32_t level = 594;
  const uint32_t word = level | level << 10 | level << 20 | 3u << 30;
  std::vector<uint32_t> pixels(width, word);
  PhAjaVideoConverter converter;
  ASSERT_TRUE(converter.prepare(
      width, 1, stride, stride, NTV2_FBF_10BIT_YCBCR,
      phAjaYuvEncoding(NTV2_FORMAT_1080p_5994_A, NTV2_VPID_Color_UHDTV),
      /*tenBitSource=*/true));
  ASSERT_TRUE(
      converter.convert(reinterpret_cast<const uint8_t *>(pixels.data())));
  std::vector<UWord> unpacked(static_cast<size_t>(width) * 2);
  UnpackLine_10BitYUVto16BitYUV(converter.data(), unpacked.data(), width);
  const int luma = static_cast<int>(std::lround(64 + 876.0 * level / 1023.0));
  for (int pixel = 0; pixel < width; ++pixel) {
    EXPECT_NEAR(unpacked[static_cast<size_t>(pixel) * 2 + 1], luma, 1)
        << "pixel " << pixel;
    EXPECT_NEAR(unpacked[static_cast<size_t>(pixel) * 2], 512, 1)
        << "chroma at " << pixel;
  }
}

// Only 10-bit YCbCr carries a 10-bit surface: the 8-bit one is refused rather
// than read wrong.
TEST(PhantomAJANTV2Formats, ATenBitSurfaceNeedsYuv10) {
  PhAjaVideoConverter converter;
  EXPECT_FALSE(converter.prepare(6, 1, 12, 12, NTV2_FBF_8BIT_YCBCR,
                                 phAjaYuvEncoding(NTV2_FORMAT_1080p_5994_A),
                                 /*tenBitSource=*/true));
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

TEST(PhantomAJANTV2Formats, InputSourceNamesRoundTrip) {
  for (int value = 0; value < static_cast<int>(NTV2_NUM_INPUTSOURCES);
       ++value) {
    const auto source = static_cast<NTV2InputSource>(value);
    const std::string name = phAjaInputSourceToString(source);
    if (name.empty())
      continue;
    SCOPED_TRACE(name);
    EXPECT_TRUE(NTV2_INPUT_SOURCE_IS_SDI(source) ||
                NTV2_INPUT_SOURCE_IS_HDMI(source));
    EXPECT_EQ(phAjaInputSourceFromString(name), source);
  }
  EXPECT_EQ(phAjaInputSourceFromString("Auto"), NTV2_INPUTSOURCE_INVALID);
  EXPECT_EQ(phAjaInputSourceFromString("Analog1"), NTV2_INPUTSOURCE_INVALID);
}

TEST(PhantomAJANTV2Formats, MissingInputDeviceOnlyOffersAuto) {
  EXPECT_EQ(phAjaInputSourceOptions("no-such-aja-device"), "Auto");
  EXPECT_EQ(phAjaInputVideoFormatOptions("no-such-aja-device"), "Auto");
  EXPECT_EQ(phAjaInputPixelFormatOptions("no-such-aja-device", "Auto", 0),
            "Auto");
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

TEST_F(PhantomAJANTV2Test, InputOptionsFollowCaptureHardware) {
  for (const auto &device : phAjaInputDevices()) {
    const std::string sources = phAjaInputSourceOptions(device.reference);
    EXPECT_TRUE(sources.starts_with("Auto"));
    EXPECT_NE(sources, "Auto");
    EXPECT_TRUE(
        phAjaInputVideoFormatOptions(device.reference).starts_with("Auto"));
    const std::string pixels =
        phAjaInputPixelFormatOptions(device.reference, "Auto", 0);
    EXPECT_TRUE(pixels.starts_with("Auto"));
  }
}

TEST(PhantomAJANTV2Formats, VpidNamesTheColorSpace) {
  EXPECT_EQ(phAjaColorSpace(NTV2_VPID_Color_Rec709, NTV2_VPID_TC_SDR_TV),
            PhColorSpace{});
  EXPECT_EQ(phAjaColorSpace(NTV2_VPID_Color_Unknown, NTV2_VPID_TC_Unspecified),
            PhColorSpace{});
  EXPECT_EQ(phAjaColorSpace(NTV2_VPID_Color_UHDTV, NTV2_VPID_TC_PQ),
            (PhColorSpace{PhColorPrimaries::BT2020, PhColorTransfer::Pq}));
  EXPECT_EQ(phAjaColorSpace(NTV2_VPID_Color_UHDTV, NTV2_VPID_TC_HLG),
            (PhColorSpace{PhColorPrimaries::BT2020, PhColorTransfer::Hlg}));
  EXPECT_EQ(phAjaColorSpace(NTV2_VPID_Color_UHDTV, NTV2_VPID_TC_SDR_TV),
            (PhColorSpace{PhColorPrimaries::BT2020, PhColorTransfer::Sdr}));
}

// What leaves on SDI has to read back as what was meant: the output's VPID is
// the input's, the other way round.
TEST(PhantomAJANTV2Formats, AnOutputsVpidSaysWhatItSends) {
  for (const auto color :
       {PhOutputColor::Sdr, PhOutputColor::Pq, PhOutputColor::Hlg}) {
    const PhColorSpace signal = phOutputColorSpace(color);
    const PhAjaVpidColor vpid = phAjaVpidColor(signal);
    EXPECT_EQ(phAjaColorSpace(vpid.colorimetry, vpid.transfer), signal)
        << static_cast<int>(color);
    EXPECT_EQ(vpid.luminance, NTV2_VPID_Luminance_YCbCr);
  }
  const PhAjaVpidColor pq =
      phAjaVpidColor(phOutputColorSpace(PhOutputColor::Pq));
  EXPECT_EQ(pq.transfer, NTV2_VPID_TC_PQ);
  EXPECT_EQ(pq.colorimetry, NTV2_VPID_Color_UHDTV);
  const PhAjaVpidColor sdr = phAjaVpidColor({});
  EXPECT_EQ(sdr.transfer, NTV2_VPID_TC_SDR_TV);
  EXPECT_EQ(sdr.colorimetry, NTV2_VPID_Color_Rec709);
}

namespace {

// The primaries and white point of two InfoFrames, which AJA's own presets
// (setBT2020, setDCIP3) give in register units.
void expectSamePrimaries(const HDRRegValues &actual,
                         const HDRRegValues &expected) {
  EXPECT_EQ(actual.redPrimaryX, expected.redPrimaryX);
  EXPECT_EQ(actual.redPrimaryY, expected.redPrimaryY);
  EXPECT_EQ(actual.greenPrimaryX, expected.greenPrimaryX);
  EXPECT_EQ(actual.greenPrimaryY, expected.greenPrimaryY);
  EXPECT_EQ(actual.bluePrimaryX, expected.bluePrimaryX);
  EXPECT_EQ(actual.bluePrimaryY, expected.bluePrimaryY);
  EXPECT_EQ(actual.whitePointX, expected.whitePointX);
  EXPECT_EQ(actual.whitePointY, expected.whitePointY);
}

} // namespace

TEST(PhantomAJANTV2Formats, HdmiHdrInfoFrameCarriesTheMetadata) {
  const PhColorSpace pq = phOutputColorSpace(PhOutputColor::Pq);
  const HDRRegValues defaults = phAjaHdrInfoFrame(pq, PhHdrMetadata{});
  HDRRegValues bt2020;
  bt2020.setBT2020();
  expectSamePrimaries(defaults, bt2020);
  EXPECT_EQ(defaults.maxMasteringLuminance, 1000);
  EXPECT_EQ(defaults.minMasteringLuminance, 1); // 0.0001 cd/m2
  EXPECT_EQ(defaults.maxContentLightLevel, 0);
  EXPECT_EQ(defaults.maxFrameAverageLightLevel, 0);
  EXPECT_EQ(defaults.electroOpticalTransferFunction, 0x02);
  EXPECT_EQ(defaults.staticMetadataDescriptorID, 0x00);

  PhHdrMetadata graded;
  graded.masteringDisplay = PhHdrMasteringDisplay::P3D65;
  graded.maxMasteringLuminance = 4000.0f;
  graded.minMasteringLuminance = 0.005f;
  graded.maxContentLightLevel = 1200.0f;
  graded.maxFrameAverageLightLevel = 400.0f;
  const HDRRegValues p3 = phAjaHdrInfoFrame(pq, graded);
  HDRRegValues dciP3;
  dciP3.setDCIP3();
  expectSamePrimaries(p3, dciP3);
  EXPECT_EQ(p3.maxMasteringLuminance, 4000);
  EXPECT_EQ(p3.minMasteringLuminance, 50);
  EXPECT_EQ(p3.maxContentLightLevel, 1200);
  EXPECT_EQ(p3.maxFrameAverageLightLevel, 400);

  const HDRRegValues hlg =
      phAjaHdrInfoFrame(phOutputColorSpace(PhOutputColor::Hlg), graded);
  EXPECT_EQ(hlg.electroOpticalTransferFunction, 0x03);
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

TEST_F(PhantomAJANTV2Test, HdmiInputPublishesOpaqueFrames) {
  const auto devices = phAjaInputDevices();
  if (devices.empty())
    GTEST_SKIP() << "no AJA capture hardware on this machine";
  if (phAjaInputSourceOptions(devices.front().reference).find("HDMI1") ==
      std::string::npos)
    GTEST_SKIP() << "device has no HDMI1 input";

  PhAjaCapture capture;
  capture.setDeviceReference(devices.front().reference);
  capture.setInputSource("HDMI1");
  capture.setVideoFormat("Auto");
  capture.setPixelFormat("Auto");
  if (!capture.open())
    GTEST_SKIP() << "device has no signal on HDMI1";

  PhVideoFrame frame;
  for (int attempt = 0; attempt < 120 && !frame.isValid(); ++attempt) {
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
    frame = capture.acquireFrame();
  }
  ASSERT_TRUE(frame.isValid()) << "no HDMI1 frame arrived";
  ASSERT_EQ(frame.format, PhPixelFormat::BGRA8);
  ASSERT_NE(frame.planeData[0], nullptr);
  for (int y = 0; y < frame.height; ++y) {
    const uint8_t *row =
        frame.planeData[0] + static_cast<size_t>(y) * frame.planeStride[0];
    for (int x = 0; x < frame.width; ++x)
      ASSERT_EQ(row[static_cast<size_t>(x) * 4 + 3], 255)
          << "transparent pixel at " << x << "," << y;
  }
  capture.close();
}

TEST_F(PhantomAJANTV2Test, HdmiInputReachesMediaPlayerLayer) {
  const auto devices = phAjaInputDevices();
  if (devices.empty())
    GTEST_SKIP() << "no AJA capture hardware on this machine";
  if (phAjaInputSourceOptions(devices.front().reference).find("HDMI1") ==
      std::string::npos)
    GTEST_SKIP() << "device has no HDMI1 input";

  auto capture = std::make_shared<PhAjaCapture>();
  capture->setDeviceReference(devices.front().reference);
  capture->setInputSource("HDMI1");
  capture->setVideoFormat("Auto");
  capture->setPixelFormat("Auto");
  if (!capture->open())
    GTEST_SKIP() << "could not open HDMI1";

  auto resource = std::make_shared<OpenCaptureResource>(capture);
  PhMediaPlayerLayerComponent player;
  player.setSource(std::static_pointer_cast<PhResource>(resource));
  player.loadNode();

  std::shared_ptr<const PhImage> image;
  for (int attempt = 0; attempt < 120 && !image; ++attempt) {
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
    player.onUpdateContent();
    image = player.providedTexture()->acquireImage();
  }
  ASSERT_NE(image, nullptr) << "MediaPlayerLayer did not accept the HDMI frame";
  EXPECT_TRUE(image->isValid());
  EXPECT_EQ(image->format(), PhPixelFormat::BGRA8);
  EXPECT_GT(image->width(), 0);
  EXPECT_GT(image->height(), 0);
  EXPECT_TRUE(player.providedTexture()->isGpuReady());

  player.unloadNode();
  capture->close();
}
