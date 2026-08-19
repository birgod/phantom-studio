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
  PhAjaOutputTarget target("no-such-aja-device", 0, 1920, 1080);
  EXPECT_FALSE(target.open());
}

TEST_F(PhantomAJANTV2Test, TargetDeclaresHardwareClockAndAudio) {
  PhAjaOutputTarget target("", 0, 1920, 1080);
  EXPECT_TRUE(target.caps().providesClock);
  EXPECT_TRUE(target.caps().acceptsAudio);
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
