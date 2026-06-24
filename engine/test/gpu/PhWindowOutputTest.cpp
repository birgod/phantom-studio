#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhWindow.hpp"
#include <SDL3/SDL.h>
#include <gtest/gtest.h>

// Manual smoke check for the GPU swapchain plumbing (P1): opens a real window,
// claims it for the GPU device, and presents an animated clear color for a
// couple of seconds. Disabled by default (needs a display); run with:
//   ./PhWindowOutputTest --gtest_also_run_disabled_tests
TEST(PhWindowOutputTest, DISABLED_PresentsClearColor) {
  if (!PhEngine::getInstance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  auto *gpu = PhEngine::getInstance().getSubsystem<PhGpuServer>();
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
