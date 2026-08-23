#include "PhDeckLinkApi.hpp"
#include "PhDeckLinkCapture.hpp"
#include "PhDeckLinkCaptures.hpp"
#include "PhDeckLinkOutputResource.hpp"
#include "PhDeckLinkOutputTarget.hpp"
#include <PhEngine.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuServer.hpp>
#include <PhGpuTexture.hpp>
#include <PhLayerCompositor.hpp>
#include <algorithm>
#include <chrono>
#include <gtest/gtest.h>
#include <thread>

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
  EXPECT_EQ(phDeckLinkPixelFormatFromString("8-bit BGRA"),
            bmdFormat8BitBGRA);
  EXPECT_EQ(phDeckLinkPixelFormatFromString("8-bit YUV 4:2:2"),
            bmdFormat8BitYUV);
  EXPECT_EQ(phDeckLinkPixelFormatToString(bmdFormat8BitBGRA), "8-bit BGRA");
  EXPECT_EQ(phDeckLinkPixelFormatToString(bmdFormat8BitYUV),
            "8-bit YUV 4:2:2");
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
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    GTEST_SKIP() << "no GPU device";
  auto *device = gs->getDevice();

  // Prefer YUV here so the asynchronous conversion path is exercised on cards
  // that support it. Otherwise this still verifies an explicit BGRA choice.
  auto selected = std::find_if(modes.begin(), modes.end(), [](const auto &mode) {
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
                                pixelFormat, selected->width,
                                selected->height);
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

  PhLayerCompositor compositor;
  PhCompositeLayer layer;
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
