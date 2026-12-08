#include "PhEngine.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "input/PhInputServer.hpp"
#include "os/PhDisplay.hpp"
#include "os/PhWindow.hpp"
#include "output/PhDisplayClock.hpp"
#include "output/PhDrmVBlank.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <thread>

#include <gtest/gtest.h>

namespace {

// The window system's events, through the engine (its input server reads them).
void pumpEvents() {
  if (auto *input = PhEngine::getInstance().findSubsystem<PhInputServer>())
    input->update();
}

} // namespace

// Manual smoke check for the GPU swapchain plumbing (P1): opens a real window,
// claims it for the GPU device, and presents an animated clear color for a
// couple of seconds. Disabled by default (needs a display); run with:
//   ./PhWindowOutputTest --gtest_also_run_disabled_tests
TEST(PhWindowOutputTest, DISABLED_PresentsClearColor) {
  if (!PhEngine::getInstance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  auto *gpu = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  ASSERT_NE(gpu, nullptr);
  auto *device = gpu->getDevice();
  ASSERT_NE(device, nullptr);

  PhWindow window(640, 360, "Phantom Output (P1)", false);
  ASSERT_TRUE(window.isValid());
  ASSERT_TRUE(device->claimWindow(window.nativeWindow()));

  for (int frame = 0; frame < 180; ++frame) {
    pumpEvents();

    auto cb = device->acquireCommandBuffer();
    ASSERT_TRUE(cb && cb->isValid());

    PhGpuTexture swapchain;
    uint32_t w = 0, h = 0;
    if (!cb->acquireSwapchainTexture(window.nativeWindow(), swapchain, w, h)) {
      cb->submit();
      continue;
    }

    const float t = static_cast<float>(frame) / 180.0f;
    PhGpuColorTargetInfo target;
    target.texture = &swapchain;
    target.clearColor = PhColor{t, 0.2f, 1.0f - t, 1.0f};
    target.clear = true;
    target.store = true;
    ASSERT_TRUE(cb->beginRenderPass(&target, 1, nullptr));
    cb->endRenderPass();
    ASSERT_TRUE(cb->submit());

    std::this_thread::sleep_for(std::chrono::milliseconds(16));
  }

  device->releaseWindow(window.nativeWindow());
  window.destroy();
  PhEngine::getInstance().finalize();
}

// Manual check that a window's display clock is that display's: opens a real
// window, and waits for the clock of the display it lands on to lock. Says
// which output it took the window to be on -- the thing to read on a machine
// with more than one. Disabled by default (needs a display); run with:
//   ./PhWindowOutputTest --gtest_also_run_disabled_tests
TEST(PhWindowOutputTest, DISABLED_AWindowsClockIsItsDisplays) {
  if (!PhEngine::getInstance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  {
    PhWindow window(640, 360, "Phantom Output (display clock)", false);
    ASSERT_TRUE(window.isValid());
    pumpEvents();
    const auto displays = PhDisplay::list();
    const auto display =
        std::ranges::find(displays, window.displayId(), &PhDisplayInfo::id);
    ASSERT_NE(display, displays.end());
    std::cout << "display: " << display->name << " at " << display->refreshRate
              << "Hz\n";
    void *sdlWindow = window.nativeWindow();
    if (const auto output = PhDrmVBlank::outputForWindow(sdlWindow))
      std::cout << "kernel output: " << output->card << " " << output->connector
                << "\n";

    auto clock = PhDisplayClock::forWindow(sdlWindow);
    if (!clock)
      GTEST_SKIP() << "this display's blank cannot be waited for";
    EXPECT_EQ(PhDisplayClock::forWindow(sdlWindow), clock)
        << "one clock per display";
    for (int i = 0; i < 300 && !clock->locked(); ++i) {
      pumpEvents();
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ASSERT_TRUE(clock->locked());
    std::cout << "display clock: " << clock->refreshHz() << "Hz\n";
    // The display's own rate: near what it is said to be, and not it.
    EXPECT_LT(std::abs(clock->refreshHz() - display->refreshRate),
              display->refreshRate * 0.01);
    window.destroy();
  }
  PhEngine::getInstance().finalize();
}
