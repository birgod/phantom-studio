#pragma once

#include "PhApi.hpp"
#include <cstdint>
#include <memory>
#include <vector>

class PhScene;
class PhGpuTexture;

/**
 * @brief Per-scene execution loop
 *
 * PhSceneLoop owns the render targets, thread, and FPS management for a single
 * PhScene instance. This separates "what the scene does" (PhScene) from "how
 * and when it runs" (PhSceneLoop), enabling independent loop configs per scene
 * in a multi-scene setup.
 *
 * Usage:
 *   auto loop = std::make_shared<PhSceneLoop>(scene);
 *   loop->setTargetFPS(60.0f);
 *   loop->setThreaded(true);
 *   loop->start();
 */
class PH_API PhSceneLoop {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhSceneLoop(std::shared_ptr<PhScene> scene);
  ~PhSceneLoop();

  PhSceneLoop(const PhSceneLoop &) = delete;
  PhSceneLoop &operator=(const PhSceneLoop &) = delete;
  PhSceneLoop(PhSceneLoop &&) = delete;
  PhSceneLoop &operator=(PhSceneLoop &&) = delete;

  // --- Lifecycle ---

  void start();
  void stop();
  void pause();
  void resume();

  // --- Scene access ---

  PhScene *getScene() const;

  // --- Thread control ---

  void setThreaded(bool threaded);
  bool isThreaded() const;

  // --- FPS ---

  void setTargetFPS(float fps);
  float getTargetFPS() const;
  float getCurrentFPS() const;

  // --- VSync ---

  void setVSyncEnabled(bool enabled);
  bool isVSyncEnabled() const;

  // --- Render target ---

  PhGpuTexture *getRenderTarget() const;
  void setRenderTargetSize(uint32_t width, uint32_t height);
  uint32_t getRenderTargetWidth() const;
  uint32_t getRenderTargetHeight() const;

  // --- Frame readback (for editor / compositor) ---

  bool readFrameData(std::vector<uint8_t> &outPixels, uint32_t &outWidth,
                     uint32_t &outHeight);

private:
  void loopThread();
  void renderFrame();
  void limitFrameRate(uint64_t frameStart, uint64_t frequency);
};
