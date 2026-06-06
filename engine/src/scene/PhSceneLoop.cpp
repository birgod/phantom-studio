#include "PhSceneLoop.hpp"
#include "PhEngine.hpp"
#include "PhEventQueue.hpp"
#include "PhEventServer.hpp"
#include "PhScene.hpp"
#include <SDL3/SDL.h>
#include <atomic>
#include <memory>
#include <thread>

struct PhSceneLoop::Impl {
  std::shared_ptr<PhScene> scene;
  PhEventQueue eventQueue;

  std::unique_ptr<std::thread> thread;
  std::atomic<bool> shouldStop{false};
  std::atomic<bool> threaded{false};

  std::atomic<float> targetFPS{60.0f};
  std::atomic<float> currentFPS{0.0f};

  uint64_t tickLastTime = 0;
  double tickAccumulator = 0.0;
};

PhSceneLoop::PhSceneLoop(std::shared_ptr<PhScene> scene)
    : _impl(std::make_unique<Impl>()) {
  _impl->scene = std::move(scene);
}

PhSceneLoop::~PhSceneLoop() { stop(); }

void PhSceneLoop::start() {
  if (!_impl->scene)
    return;

  if (auto *es = PhEngine::getInstance().getSubsystem<PhEventServer>())
    es->registerQueue(_impl->scene.get(), &_impl->eventQueue);

  _impl->scene->start();

  if (_impl->threaded.load(std::memory_order_acquire)) {
    _impl->shouldStop.store(false, std::memory_order_release);
    _impl->thread =
        std::make_unique<std::thread>([this]() { this->loopThread(); });
  }
}

void PhSceneLoop::stop() {
  if (_impl->thread && _impl->thread->joinable()) {
    _impl->shouldStop.store(true, std::memory_order_release);
    _impl->thread->join();
    _impl->thread.reset();
  }

  if (auto *es = PhEngine::getInstance().getSubsystem<PhEventServer>())
    es->unregisterQueue(_impl->scene.get());

  if (_impl->scene)
    _impl->scene->stop();
}

void PhSceneLoop::pause() {
  if (_impl->scene)
    _impl->scene->pause();
}

void PhSceneLoop::resume() {
  if (_impl->scene)
    _impl->scene->resume();
}

PhScene *PhSceneLoop::getScene() const { return _impl->scene.get(); }

void PhSceneLoop::setThreaded(bool threaded) {
  _impl->threaded.store(threaded, std::memory_order_release);
}

bool PhSceneLoop::isThreaded() const {
  return _impl->threaded.load(std::memory_order_acquire);
}

void PhSceneLoop::setTargetFPS(float fps) {
  _impl->targetFPS.store(fps, std::memory_order_release);
}

float PhSceneLoop::getTargetFPS() const {
  return _impl->targetFPS.load(std::memory_order_acquire);
}

float PhSceneLoop::getCurrentFPS() const {
  return _impl->currentFPS.load(std::memory_order_acquire);
}

void PhSceneLoop::loopThread() {
  const uint64_t frequency = SDL_GetPerformanceFrequency();
  uint64_t lastTime = SDL_GetPerformanceCounter();

  while (!_impl->shouldStop.load(std::memory_order_acquire)) {
    if (!_impl->scene ||
        _impl->scene->getSceneState() != PhScene::SceneState::Running) {
      const float fps = _impl->targetFPS.load(std::memory_order_relaxed);
      SDL_Delay(fps > 0.0f ? static_cast<uint32_t>(1000.0f / fps) : 16u);
      lastTime = SDL_GetPerformanceCounter();
      continue;
    }

    const uint64_t now = SDL_GetPerformanceCounter();
    double frameTime =
        static_cast<double>(now - lastTime) / static_cast<double>(frequency);
    lastTime = now;
    if (frameTime > 0.25)
      frameTime = 0.25;

    stepUpdate(frameTime);

    // Pace the update thread to the target rate.
    const float target = _impl->targetFPS.load(std::memory_order_relaxed);
    if (target > 0.0f) {
      const double targetFrameTime = 1.0 / static_cast<double>(target);
      const uint64_t targetTicks =
          static_cast<uint64_t>(targetFrameTime * static_cast<double>(frequency));
      const uint64_t elapsed = SDL_GetPerformanceCounter() - now;
      if (elapsed < targetTicks) {
        const uint32_t sleepMs = static_cast<uint32_t>(
            ((targetTicks - elapsed) * 1000) / frequency);
        if (sleepMs > 0)
          SDL_Delay(sleepMs);
      }
    }

    const double total =
        static_cast<double>(SDL_GetPerformanceCounter() - now) /
        static_cast<double>(frequency);
    if (total > 0.0)
      _impl->currentFPS.store(static_cast<float>(1.0 / total),
                              std::memory_order_relaxed);
  }
}

void PhSceneLoop::stepUpdate(double frameTime) {
  constexpr double fixedDt = 1.0 / 60.0;

  _impl->eventQueue.drain(
      [this](const PhEvent &e) { _impl->scene->onSceneEvent(e); });

  _impl->tickAccumulator += frameTime;
  while (_impl->tickAccumulator >= fixedDt) {
    _impl->scene->update(fixedDt);
    _impl->tickAccumulator -= fixedDt;
  }
}

void PhSceneLoop::tick() {
  if (_impl->threaded.load(std::memory_order_acquire))
    return;
  if (!_impl->scene ||
      _impl->scene->getSceneState() != PhScene::SceneState::Running)
    return;

  const uint64_t frequency = SDL_GetPerformanceFrequency();
  const uint64_t now = SDL_GetPerformanceCounter();

  if (_impl->tickLastTime == 0) {
    _impl->tickLastTime = now;
    return;
  }

  double frameTime = static_cast<double>(now - _impl->tickLastTime) /
                     static_cast<double>(frequency);
  _impl->tickLastTime = now;
  if (frameTime > 0.25)
    frameTime = 0.25;

  stepUpdate(frameTime);
}
