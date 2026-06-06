#pragma once

#include "PhApi.hpp"
#include <memory>

class PhScene;

/**
 * @brief Per-scene update/lifecycle driver (headless, GPU-free)
 *
 * PhSceneLoop owns "how and when a scene runs" — lifecycle (start/stop/pause/
 * resume), the event-queue pump, and the fixed-timestep update — independent of
 * rendering. It never touches the GPU, so it works in headless contexts (CLI
 * runners, non-rendering scenes such as PhGraphScene).
 *
 * Rendering is a separate concern: editor viewports render scenes via their own
 * Qt Scene Graph items; offscreen rendering, when needed, belongs to a
 * dedicated render loop rather than here.
 *
 * Advance the scene either by calling tick() from an external loop
 * (non-threaded) or by enabling a background update thread via setThreaded().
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

  void start();
  void stop();
  void pause();
  void resume();

  // Advance one frame for non-threaded use. No-op when threaded.
  void tick();

  PhScene *getScene() const;

  void setThreaded(bool threaded);
  bool isThreaded() const;

  void setTargetFPS(float fps);
  float getTargetFPS() const;
  float getCurrentFPS() const;

private:
  void loopThread();
  void stepUpdate(double frameTime);
};
