#include "PhSceneLoop.hpp"
#include "PhEngine.hpp"
#include "PhEventQueue.hpp"
#include "PhEventServer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuTexture.hpp"
#include "PhGraphicsServer.hpp"
#include "PhScene.hpp"
#include <SDL3/SDL.h>
#include <array>
#include <atomic>
#include <thread>
#include <vector>

struct PhSceneLoop::Impl {
  std::shared_ptr<PhScene> scene;
  PhEventQueue eventQueue;

  std::unique_ptr<std::thread> thread;
  std::atomic<bool> shouldStop{false};
  std::atomic<bool> threaded{false};

  std::atomic<float> targetFPS{60.0f};
  std::atomic<float> currentFPS{0.0f};
  std::atomic<bool> vsyncEnabled{false};

  uint64_t tickLastTime = 0;
  double tickAccumulator = 0.0;

  std::unique_ptr<PhGpuTexture> renderTarget;
  std::unique_ptr<PhGpuTexture> depthTarget;
  uint32_t renderWidth = 1920;
  uint32_t renderHeight = 1080;

  static constexpr size_t RING_SIZE = 3;
  struct FrameData {
    std::atomic<bool> ready{false};
    std::vector<uint8_t> pixels;
    uint32_t width = 0;
    uint32_t height = 0;
  };
  std::array<FrameData, RING_SIZE> ring;
  std::atomic<size_t> writeIndex{0};
  std::atomic<size_t> readIndex{0};
  std::atomic<uint64_t> frameCount{0};
};

PhSceneLoop::PhSceneLoop(std::shared_ptr<PhScene> scene)
    : _impl(std::make_unique<Impl>()) {
  _impl->scene = std::move(scene);
}

PhSceneLoop::~PhSceneLoop() { stop(); }

void PhSceneLoop::start() {
  if (!_impl->scene) {
    return;
  }

  auto *engine = &PhEngine::getInstance();
  auto *gs = engine->getSubsystem<PhGraphicsServer>();
  if (!gs || !gs->getDevice()) {
    return;
  }

  auto *device = gs->getDevice();

  _impl->renderTarget = device->newTexture();
  _impl->renderTarget->setFormat(PhGpuTextureFormat::RGBA8);
  _impl->renderTarget->setSize(_impl->renderWidth, _impl->renderHeight);
  _impl->renderTarget->setUsage(static_cast<PhGpuTextureUsage>(
      static_cast<uint32_t>(PhGpuTextureUsage::ColorTarget) |
      static_cast<uint32_t>(PhGpuTextureUsage::Sampler)));
  if (!_impl->renderTarget->create()) {
    return;
  }

  _impl->depthTarget = device->newTexture();
  _impl->depthTarget->setFormat(PhGpuTextureFormat::D24S8);
  _impl->depthTarget->setSize(_impl->renderWidth, _impl->renderHeight);
  _impl->depthTarget->setUsage(PhGpuTextureUsage::DepthStencilTarget);
  if (!_impl->depthTarget->create()) {
    return;
  }

  if (auto *es = engine->getSubsystem<PhEventServer>())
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

  if (_impl->scene) {
    _impl->scene->stop();
  }

  _impl->renderTarget.reset();
  _impl->depthTarget.reset();
}

void PhSceneLoop::pause() {
  if (_impl->scene) {
    _impl->scene->pause();
  }
}

void PhSceneLoop::resume() {
  if (_impl->scene) {
    _impl->scene->resume();
  }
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

void PhSceneLoop::setVSyncEnabled(bool enabled) {
  _impl->vsyncEnabled.store(enabled, std::memory_order_release);
}

bool PhSceneLoop::isVSyncEnabled() const {
  return _impl->vsyncEnabled.load(std::memory_order_acquire);
}

PhGpuTexture *PhSceneLoop::getRenderTarget() const {
  return _impl->renderTarget.get();
}

void PhSceneLoop::setRenderTargetSize(uint32_t width, uint32_t height) {
  _impl->renderWidth = width;
  _impl->renderHeight = height;
}

uint32_t PhSceneLoop::getRenderTargetWidth() const {
  return _impl->renderWidth;
}

uint32_t PhSceneLoop::getRenderTargetHeight() const {
  return _impl->renderHeight;
}

bool PhSceneLoop::readFrameData(std::vector<uint8_t> &outPixels,
                                uint32_t &outWidth, uint32_t &outHeight) {
  size_t readIdx = _impl->readIndex.load(std::memory_order_acquire);
  size_t writeIdx = _impl->writeIndex.load(std::memory_order_acquire);

  if (readIdx == writeIdx) {
    return false;
  }

  auto &frame = _impl->ring[readIdx];
  if (!frame.ready.load(std::memory_order_acquire)) {
    return false;
  }

  outPixels = frame.pixels;
  outWidth = frame.width;
  outHeight = frame.height;

  frame.ready.store(false, std::memory_order_release);
  _impl->readIndex.store((readIdx + 1) % Impl::RING_SIZE,
                         std::memory_order_release);
  return true;
}

void PhSceneLoop::loopThread() {
  uint64_t frequency = SDL_GetPerformanceFrequency();
  uint64_t lastTime = SDL_GetPerformanceCounter();
  double accumulator = 0.0;
  constexpr double fixedDt = 1.0 / 60.0;

  while (!_impl->shouldStop.load(std::memory_order_acquire)) {
    if (!_impl->scene ||
        _impl->scene->getSceneState() != PhScene::SceneState::Running) {
      const float fps = _impl->targetFPS.load(std::memory_order_relaxed);
      SDL_Delay(fps > 0.0f ? static_cast<uint32_t>(1000.0f / fps) : 16u);
      lastTime = SDL_GetPerformanceCounter();
      accumulator = 0.0;
      continue;
    }

    uint64_t now = SDL_GetPerformanceCounter();
    double frameTime =
        static_cast<double>(now - lastTime) / static_cast<double>(frequency);
    lastTime = now;

    if (frameTime > 0.25) {
      frameTime = 0.25;
    }

    stepUpdate(frameTime);

    renderFrame();
    limitFrameRate(now, frequency);
  }
}

void PhSceneLoop::stepUpdate(double frameTime) {
  constexpr double fixedDt = 1.0 / 60.0;

  _impl->eventQueue.drain([this](const PhEvent &e) {
    _impl->scene->onSceneEvent(e);
  });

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

  uint64_t frequency = SDL_GetPerformanceFrequency();
  uint64_t now = SDL_GetPerformanceCounter();

  if (_impl->tickLastTime == 0) {
    _impl->tickLastTime = now;
    return;
  }

  double frameTime =
      static_cast<double>(now - _impl->tickLastTime) / static_cast<double>(frequency);
  _impl->tickLastTime = now;

  if (frameTime > 0.25)
    frameTime = 0.25;

  stepUpdate(frameTime);
}

void PhSceneLoop::renderFrame() {
  auto *engine = &PhEngine::getInstance();
  auto *gs = engine->getSubsystem<PhGraphicsServer>();
  if (!gs) {
    return;
  }

  auto *device = gs->getDevice();
  if (!device) {
    return;
  }

  auto cmd = device->acquireCommandBuffer();
  if (!cmd || !cmd->isValid()) {
    return;
  }

  PhGpuColorTargetInfo colorInfo{};
  colorInfo.texture = _impl->renderTarget.get();
  colorInfo.clearColor = PhColor(0.2f, 0.2f, 0.2f, 1.0f);
  colorInfo.clear = true;
  colorInfo.store = true;

  PhGpuDepthStencilTargetInfo depthInfo{};
  depthInfo.texture = _impl->depthTarget.get();
  depthInfo.clearDepth = 1.0f;
  depthInfo.clearStencil = 0;
  depthInfo.clearDepthEnabled = true;
  depthInfo.clearStencilEnabled = false;
  depthInfo.storeDepth = true;
  depthInfo.storeStencil = false;

  if (!cmd->beginRenderPass(&colorInfo, 1, &depthInfo)) {
    return;
  }

  _impl->scene->onSceneRender(*cmd);

  cmd->endRenderPass();
  cmd->submit();

  _impl->frameCount.fetch_add(1, std::memory_order_relaxed);
}

void PhSceneLoop::limitFrameRate(uint64_t frameStart, uint64_t frequency) {
  float target = _impl->targetFPS.load(std::memory_order_relaxed);
  if (target <= 0.0f) {
    return;
  }

  double targetFrameTime = 1.0 / static_cast<double>(target);
  uint64_t targetTicks =
      static_cast<uint64_t>(targetFrameTime * static_cast<double>(frequency));
  uint64_t now = SDL_GetPerformanceCounter();
  uint64_t elapsed = now - frameStart;

  if (elapsed < targetTicks) {
    uint64_t remaining = targetTicks - elapsed;
    uint64_t oneMs = frequency / 1000;
    if (remaining > oneMs) {
      uint32_t sleepMs =
          static_cast<uint32_t>(((remaining - oneMs) * 1000) / frequency);
      if (sleepMs > 0) {
        SDL_Delay(sleepMs);
      }
    }
    while (SDL_GetPerformanceCounter() - frameStart < targetTicks) {
    }
  }

  uint64_t end = SDL_GetPerformanceCounter();
  double total =
      static_cast<double>(end - frameStart) / static_cast<double>(frequency);
  _impl->currentFPS.store(static_cast<float>(1.0 / total),
                          std::memory_order_relaxed);
}
