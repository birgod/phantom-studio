#include "PhDeckLinkApi.hpp"
#include "PhDeckLinkCapture.hpp"
#include "PhDeckLinkCaptures.hpp"
#include "PhDeckLinkOutputTarget.hpp"
#include <PhEngine.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuServer.hpp>
#include <PhGpuTexture.hpp>
#include <PhLayerCompositor.hpp>
#include <chrono>
#include <thread>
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
// Video reaches this code and must come back empty-handed rather than fall over.
TEST_F(PhantomDeckLinkTest, EnumerationSurvivesAMachineWithNoDriver) {
  const auto devices = phDeckLinkDevices();
  for (const auto &device : devices)
    EXPECT_FALSE(device.name.empty()) << "a listed device has to be nameable";
  SUCCEED() << devices.size() << " DeckLink output device(s)";
}

// Naming a device that is not there is a failure to open, not a crash and not a
// silent fallback onto some other card.
TEST_F(PhantomDeckLinkTest, OpeningAnAbsentDeviceFails) {
  PhOutputTargetParams params;
  params.title = "Phantom Test";
  params.deviceId = "no such DeckLink device";
  PhDeckLinkOutputTarget target(params);
  EXPECT_FALSE(target.open());
}

// A target carries sound: SDI embeds it in the same signal, so the output
// server has to hand it a tap.
TEST_F(PhantomDeckLinkTest, TargetDeclaresItTakesAudio) {
  PhOutputTargetParams params;
  PhDeckLinkOutputTarget target(params);
  EXPECT_TRUE(target.caps().acceptsAudio);
}

// With a card present, opening it must settle on a real mode and say which.
TEST_F(PhantomDeckLinkTest, OpensTheFirstDeviceWhenOneIsFitted) {
  const auto devices = phDeckLinkDevices();
  if (devices.empty())
    GTEST_SKIP() << "no DeckLink hardware on this machine";

  PhOutputTargetParams params;
  params.title = "Phantom Test";
  params.width = 1920;
  params.height = 1080;
  PhDeckLinkOutputTarget target(params);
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
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    GTEST_SKIP() << "no GPU device";
  auto *device = gs->getDevice();

  PhOutputTargetParams params;
  params.title = "Phantom Clock Test";
  params.width = 1920;
  params.height = 1080;
  PhDeckLinkOutputTarget target(params);
  ASSERT_TRUE(target.open());
  EXPECT_TRUE(target.caps().providesClock)
      << "the card's clock drives presentation now";

  auto texture = device->newTexture();
  texture->setFormat(PhGpuTextureFormat::BGRA8);
  texture->setSize(1920, 1080);
  texture->setUsage(PhGpuTextureUsage::ColorTarget |
                    PhGpuTextureUsage::Sampler);
  ASSERT_TRUE(texture->create());

  PhLayerCompositor compositor;
  PhCompositeLayer layer;
  layer.texture = texture.get();

  // Feed it for a while, the way the output server would.
  const auto begin = std::chrono::steady_clock::now();
  const uint64_t before = target.framesDisplayed();
  while (std::chrono::steady_clock::now() - begin <
         std::chrono::milliseconds(500)) {
    target.present(compositor, {layer});
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  const uint64_t taken = target.framesDisplayed() - before;

  // Half a second of any broadcast mode is at least a dozen frames, and this
  // thread never asked for a single one of them.
  EXPECT_GT(taken, 10u) << "the card never came back for a frame";
  target.close();
}
