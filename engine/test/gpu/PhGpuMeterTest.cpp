#include <PhEngine.hpp>
#include <core/PhStepProfile.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuMeter.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>

#include <chrono>
#include <memory>
#include <optional>
#include <thread>

#include <gtest/gtest.h>

namespace {

class PhGpuMeterTest : public ::testing::Test {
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
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    device = gs ? gs->device() : nullptr;
    if (!device)
      GTEST_SKIP() << "no GPU device";
    for (auto *texture : {&from, &to}) {
      *texture = device->newTexture();
      (*texture)->setSize(4096, 4096);
      (*texture)->setUsage(PhGpuTextureUsage::ColorTarget |
                           PhGpuTextureUsage::Sampler);
      ASSERT_TRUE((*texture)->create());
    }
  }

  // Copies of a big picture: some milliseconds for a fast GPU.
  void keepBusy(int copies) {
    auto cb = device->acquireCommandBuffer();
    ASSERT_NE(cb, nullptr);
    for (int i = 0; i < copies; ++i)
      cb->blitTexture(*from, *to, 0, 0, 4096, 4096, PhColor());
    ASSERT_TRUE(cb->submit(/*waitForIdle=*/false));
  }

  PhGpuDevice *device = nullptr;
  std::unique_ptr<PhGpuTexture> from, to;
};

bool PhGpuMeterTest::_engineReady = false;

} // namespace

TEST_F(PhGpuMeterTest, TheGpuIsAsBusyAsItIsKept) {
  EXPECT_LT(PhGpuMeter::load(), 0.0f) << "nobody watches";
  const PhGpuMeter::Watch watch;
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  EXPECT_LT(PhGpuMeter::load(), 0.1f);
  // Never without work, for longer than it looks back.
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(1300);
  while (std::chrono::steady_clock::now() < until) {
    keepBusy(20);
    keepBusy(20);
    PhGpuMeter::drain();
  }
  EXPECT_GT(PhGpuMeter::load(), 0.7f);
  std::this_thread::sleep_for(std::chrono::milliseconds(1100));
  EXPECT_LT(PhGpuMeter::load(), 0.05f);
}

TEST_F(PhGpuMeterTest, AStepIsToldWhatTheGpuDidForIt) {
  const PhGpuMeter::Watch watch;
  const PhStepProfile::Watch steps;
  PhStepProfile profile;
  {
    PhStepProfile::Step step(profile, 16.0);
    keepBusy(20);
  }
  {
    PhStepProfile::Step step(profile, 16.0);
  }
  keepBusy(20); // for no step
  PhGpuMeter::drain();
  EXPECT_GT(profile.steps()[0].gpuMs, 0.05f);
  EXPECT_EQ(profile.steps()[1].gpuMs, 0.0f);
}

TEST_F(PhGpuMeterTest, WatchesComeAndGoWhileOthersSubmit) {
  for (int i = 0; i < 30; ++i) {
    std::optional<PhGpuMeter::Watch> watch(std::in_place);
    keepBusy(1);
    watch.reset();
    keepBusy(1);
  }
  EXPECT_FALSE(PhGpuMeter::isWatched());
  PhGpuMeter::drain();
}
