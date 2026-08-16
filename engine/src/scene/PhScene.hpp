#pragma once

#include "PhApi.hpp"
#include "PhEvent.hpp"
#include "PhFrameRate.hpp"
#include "PhObject.hpp"
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

class PhGpuCommandBuffer;

class PH_API PhScene : public PhObject {
public:
  enum class SceneType { Scene3D, Scene2D, SceneGraph, Output, Custom };
  enum class SceneState { Stopped, Running, Paused };

  // Whether scenes of this type are PhScene2d: the ordinary sort and the output
  // layout, which is a 2D scene with a different job. Everything that works on
  // 2D nodes -- the viewport, the outliner, the archive -- asks this rather
  // than comparing to Scene2D, which stopped being the same question the moment
  // there was a second one.
  static constexpr bool isScene2dType(SceneType type) {
    return type == SceneType::Scene2D || type == SceneType::Output;
  }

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

  void load();
  void unload();
  bool isLoaded() const;

  void start();
  void stop();
  void update(double deltaTime);
  // Advance a single update independent of run state (editor stepping).
  void step(double deltaTime = 1.0 / 60.0);
  void pause();
  void resume();

  SceneType getSceneType() const;
  SceneState getSceneState() const;

  void setRenderTargetSize(uint32_t width, uint32_t height);
  uint32_t getRenderTargetWidth() const;
  uint32_t getRenderTargetHeight() const;

  virtual void onSceneRender(PhGpuCommandBuffer &commandBuffer);
  virtual void onSceneEvent(const PhEvent &event);
  virtual void onSceneEvent(const PhEventEnvelope &event);

  virtual bool dispatchEvent(const PhEvent &event);
  virtual bool dispatchEvent(const PhEventEnvelope &event);
  virtual void flushPendingDeletions();

  // Flat list of addressable objects in the scene (nodes, components, ...),
  // used by editors to offer targets for cross-scene references. Default empty.
  virtual std::vector<PhObject *> collectObjects() const;
  PhObject *findObjectById(std::string_view id) const;
  PhObject *findObjectByIdString(const std::string &id) const;

  // Whether the scene holds live streaming content (video / webcam) that keeps
  // changing without an explicit edit, so a runtime must keep redrawing it even
  // while stopped. Default false; overridden by scene types that can hold it.
  virtual bool hasLiveContent() const { return false; }

  // Bring every object's content up to date for this step: decoded frames,
  // captures, anything that arrives on its own. Runs once per step, before any
  // view is drawn, so a source with a playhead advances once no matter how many
  // views there are (or whether there are any). Default does nothing; scene
  // types walk their own objects. See PhSceneObject::updateContent.
  virtual void updateContent() {}

  bool isRunning() const;
  void setRunning(bool running);

  bool autoStart() const;
  void setAutoStart(bool autoStart);

  PhFrameRate frameRate() const;
  void setFrameRate(PhFrameRate frameRate);
  float customFrameRate() const;
  void setCustomFrameRate(float fps);
  // Resolved playback rate in frames-per-second, honoring Fps_Custom.
  float resolvedFps() const;
  // The same rate as the ratio it actually is, for anything that has to declare
  // it outside the engine (see PhFrameRatio).
  PhFrameRatio resolvedFrameRatio() const;

protected:
  virtual void onSceneLoad();
  virtual void onSceneUnload();
  virtual void onSceneStart();
  virtual void onSceneStop();
  virtual void onScenePause();
  virtual void onSceneResume();
  virtual void onSceneUpdate(double deltaTime);

  void setSceneState(SceneState state);
};
