#include "PhEngine.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "os/PhWindow.hpp"
#include "output/PhDisplayClock.hpp"
#include "output/PhDrmVBlank.hpp"

#include <chrono>
#include <cmath>
#include <iostream>
#include <thread>

#include <SDL3/SDL.h>
#include <gtest/gtest.h>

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
    SDL_PumpEvents();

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

    SDL_Delay(16);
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
    auto *sdlWindow = static_cast<SDL_Window *>(window.nativeWindow());
    SDL_SyncWindow(sdlWindow);
    const SDL_DisplayID display = SDL_GetDisplayForWindow(sdlWindow);
    const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(display);
    ASSERT_NE(mode, nullptr);
    std::cout << "window system: " << SDL_GetCurrentVideoDriver()
              << ", display: " << SDL_GetDisplayName(display) << " at "
              << mode->refresh_rate << "Hz\n";
    if (const auto output = PhDrmVBlank::outputForWindow(sdlWindow))
      std::cout << "kernel output: " << output->card << " " << output->connector
                << "\n";

    auto clock = PhDisplayClock::forWindow(sdlWindow);
    if (!clock)
      GTEST_SKIP() << "this display's blank cannot be waited for";
    EXPECT_EQ(PhDisplayClock::forWindow(sdlWindow), clock)
        << "one clock per display";
    for (int i = 0; i < 300 && !clock->locked(); ++i) {
      SDL_PumpEvents();
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ASSERT_TRUE(clock->locked());
    std::cout << "display clock: " << clock->refreshHz() << "Hz\n";
    // The display's own rate: near what it is said to be, and not it.
    EXPECT_LT(std::abs(clock->refreshHz() - mode->refresh_rate),
              mode->refresh_rate * 0.01);
    window.destroy();
  }
  PhEngine::getInstance().finalize();
}
