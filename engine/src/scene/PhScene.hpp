#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include <cstdint>
#include <memory>

class PhGpuCommandBuffer;

/**
 * @brief Abstract scene base class
 *
 * PhScene defines what a scene IS and what it does (lifecycle + rendering).
 * How and when it runs (thread, FPS, render targets) is managed separately
 * by PhSceneLoop.
 *
 * Subclass PhScene3d (or Scene2D, etc.) for concrete scene logic.
 */
class PH_API PhScene : public PhObject {
public:
  enum class SceneType { Scene3D, Scene2D, SceneGraph, Custom };
  enum class SceneState { Stopped, Running, Paused };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhScene(SceneType type);
  ~PhScene() override;

  PhScene(const PhScene &) = delete;
  PhScene &operator=(const PhScene &) = delete;
  PhScene(PhScene &&) = delete;
  PhScene &operator=(PhScene &&) = delete;

  // --- Lifecycle ---

  void start();
  void stop();
  void update(double deltaTime);
  void pause();
  void resume();

  // --- State ---

  SceneType getSceneType() const;
  SceneState getSceneState() const;

  // --- Render target size config (actual GPU textures live in PhSceneLoop) ---

  void setRenderTargetSize(uint32_t width, uint32_t height);
  uint32_t getRenderTargetWidth() const;
  uint32_t getRenderTargetHeight() const;

  // --- Render hook (called by PhSceneLoop inside a render pass) ---

  virtual void onSceneRender(PhGpuCommandBuffer &commandBuffer);

protected:
  virtual void onSceneStart();
  virtual void onSceneStop();
  virtual void onScenePause();
  virtual void onSceneResume();
  virtual void onSceneUpdate(double deltaTime);

  void setSceneState(SceneState state);
};
