#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include <cstdint>
#include <memory>
#include <vector>

class PhNode;
class PhGpuTexture;
class PhGpuCommandBuffer;

/**
 * @brief Base scene class
 *
 * PhScene represents a single scene that can run independently with its own
 * thread and FPS. Scenes can be 3D, 2D, or custom types.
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

  // Delete copy and move
  PhScene(const PhScene &) = delete;
  PhScene &operator=(const PhScene &) = delete;
  PhScene(PhScene &&) = delete;
  PhScene &operator=(PhScene &&) = delete;

  // Scene lifecycle
  void start();
  void stop();
  void update(double deltaTime);

  /**
   * @brief Pause the scene
   */
  void pause();

  /**
   * @brief Resume the scene
   */
  void resume();

  // Thread control
  /**
   * @brief Enable/disable threaded execution
   * @param threaded true to run in separate thread
   */
  void setThreaded(bool threaded);

  /**
   * @brief Check if scene is threaded
   */
  bool isThreaded() const;

  /**
   * @brief Set target FPS for the scene
   * @param fps Target frames per second (0 = unlimited)
   */
  void setTargetFPS(float fps);

  /**
   * @brief Get target FPS
   */
  float getTargetFPS() const;

  /**
   * @brief Get current FPS
   */
  float getCurrentFPS() const;

  // Scene graph root
  /**
   * @brief Get root node of the scene
   */
  PhNode *getRootNode();
  const PhNode *getRootNode() const;

  // Render target
  /**
   * @brief Get render target texture
   */
  PhGpuTexture *getRenderTarget();

  /**
   * @brief Set render target size
   * @param width Width in pixels
   * @param height Height in pixels
   */
  void setRenderTargetSize(uint32_t width, uint32_t height);

  /**
   * @brief Get render target width
   */
  uint32_t getRenderTargetWidth() const;

  /**
   * @brief Get render target height
   */
  uint32_t getRenderTargetHeight() const;

  // State
  /**
   * @brief Get scene type
   */
  SceneType getSceneType() const;

  /**
   * @brief Get scene state
   */
  SceneState getSceneState() const;

  // VSync control
  /**
   * @brief Enable/disable VSync
   * @param enabled true to enable VSync
   */
  void setVSyncEnabled(bool enabled);

  /**
   * @brief Check if VSync is enabled
   */
  bool isVSyncEnabled() const;

  /**
   * @brief Read latest frame data (for QML/editor integration)
   * @param outPixels Output pixel data (RGBA8)
   * @param outWidth Output width
   * @param outHeight Output height
   * @return true if new frame data was available
   */
  bool readFrameData(std::vector<uint8_t> &outPixels, uint32_t &outWidth,
                     uint32_t &outHeight);

protected:
  // Override these for custom scene logic
  /**
   * @brief Called when scene starts
   */
  virtual void onSceneStart();

  /**
   * @brief Called when scene stops
   */
  virtual void onSceneStop();

  /**
   * @brief Called when scene pauses
   */
  virtual void onScenePause();

  /**
   * @brief Called when scene resumes
   */
  virtual void onSceneResume();

  /**
   * @brief Called every fixed timestep update
   * @param deltaTime Fixed delta time in seconds
   */
  virtual void onSceneUpdate(double deltaTime);

  /**
   * @brief Called every frame to render
   * @param commandBuffer Command buffer for recording render commands
   */
  virtual void onSceneRender(PhGpuCommandBuffer &commandBuffer);

  // Thread entry point (called internally)
  void sceneThreadLoop();

  // Render a single frame
  void renderFrame();

  // FPS limiting with SDL3
  void limitFrameRateWithSDL(uint64_t frameStart, uint64_t frequency);

  // Access to impl for derived classes
  void setSceneState(SceneState state);
  void setCurrentFPS(float fps);
  void incrementFrameCount();
};
