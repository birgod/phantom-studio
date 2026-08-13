#include "PhDeckLinkApi.hpp"
#include "PhDeckLinkOutputTarget.hpp"
#include <PhEngine.hpp>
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
