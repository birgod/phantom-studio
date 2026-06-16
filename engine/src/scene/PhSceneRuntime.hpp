#pragma once

#include "PhApi.hpp"
#include "PhEvent.hpp"
#include <functional>
#include <memory>

class PhScene;

/**
 * @brief Per-scene execution context (headless, GPU-free)
 *
 * PhSceneRuntime owns lifecycle, the event mailbox, and fixed-timestep updates.
 * Rendering and editor commands will move into this execution context in later
 * migration stages.
 *
 * The first migration stage remains GPU-free. Render outputs will be owned here
 * once viewport rendering moves off the Qt render thread.
 *
 * Advance the scene either by calling tick() from an external loop
 * (non-threaded) or by enabling a background update thread via setThreaded().
 */
class PH_API PhSceneRuntime {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  using Task = std::function<void(PhScene &)>;

  explicit PhSceneRuntime(std::shared_ptr<PhScene> scene);
  ~PhSceneRuntime();

  PhSceneRuntime(const PhSceneRuntime &) = delete;
  PhSceneRuntime &operator=(const PhSceneRuntime &) = delete;
  PhSceneRuntime(PhSceneRuntime &&) = delete;
  PhSceneRuntime &operator=(PhSceneRuntime &&) = delete;

  void start();
  void stop();
  void pause();
  void resume();

  // Advance one frame for non-threaded use. No-op when threaded.
  void tick();

  void postEvent(PhEventEnvelope event);
  void postTask(Task task);

  PhScene *getScene() const;

  void setThreaded(bool threaded);
  bool isThreaded() const;

  void setTargetFPS(float fps);
  float getTargetFPS() const;
  float getCurrentFPS() const;

private:
  void loopThread();
  void stepRuntime(double frameTime);
};
