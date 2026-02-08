#include "PhScene.hpp"
#include "PhEngine.hpp"
#include "PhGraphicsServer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuTexture.hpp"
#include "PhNode.hpp"
#include <SDL3/SDL.h>
#include <array>
#include <atomic>
#include <iostream>
#include <thread>
#include <vector>

struct PhScene::Impl {
  // Scene configuration
  PhScene::SceneType sceneType;
  std::atomic<PhScene::SceneState> sceneState{PhScene::SceneState::Stopped};
  std::atomic<bool> threaded{false};
  std::atomic<bool> vsyncEnabled{false};
  std::atomic<float> targetFPS{60.0f};
  std::atomic<float> currentFPS{0.0f};

  // Scene graph
  std::unique_ptr<PhNode> rootNode;

  // Render target (for off-screen rendering)
  std::unique_ptr<PhGpuTexture> renderTarget;
  std::unique_ptr<PhGpuTexture> depthTarget;
  uint32_t renderWidth = 1920;
  uint32_t renderHeight = 1080;

  // Threading
  std::unique_ptr<std::thread> sceneThread;
  std::atomic<bool> shouldStop{false};

  // Fixed timestep accumulator
  double accumulator = 0.0;
  double fixedDeltaTime = 1.0 / 60.0; // 60 FPS update rate

  // Frame synchronization (lock-free ring buffer)
  static constexpr size_t RING_BUFFER_SIZE = 3;
  struct FrameData {
    std::atomic<bool> ready{false};
    std::vector<uint8_t> pixelData;
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t frameNumber = 0;
    double timestamp = 0.0;
  };
  std::array<FrameData, RING_BUFFER_SIZE> frameRingBuffer;
  std::atomic<size_t> writeIndex{0};
  std::atomic<size_t> readIndex{0};
  std::atomic<uint64_t> frameCount{0};

  // Timing
  uint64_t lastFrameTime = 0;
  uint64_t startTime = 0;
};

PhScene::PhScene(SceneType type) : _impl(std::make_unique<Impl>()) {
  _impl->sceneType = type;
  _impl->rootNode = std::make_unique<PhNode>("Root");
  _impl->rootNode->setScene(this);
}

PhScene::~PhScene() { stop(); }

void PhScene::start() {
  if (_impl->sceneState.load(std::memory_order_acquire) !=
      SceneState::Stopped) {
    std::cerr << "Scene is already running or paused." << std::endl;
    return;
  }

  std::cout << "Starting scene..." << std::endl;

  // Initialize render targets
  auto *engine = &PhEngine::getInstance();
  auto *graphicsServer = engine->getServer<PhGraphicsServer>();
  if (!graphicsServer || !graphicsServer->getDevice()) {
    std::cerr << "GraphicsServer or GpuDevice not available." << std::endl;
    return;
  }

  auto *device = graphicsServer->getDevice();

  // Create render target
  _impl->renderTarget = device->newTexture();
  _impl->renderTarget->setFormat(PhGpuTextureFormat::RGBA8);
  _impl->renderTarget->setSize(_impl->renderWidth, _impl->renderHeight);
  _impl->renderTarget->setUsage(static_cast<PhGpuTextureUsage>(
      static_cast<uint32_t>(PhGpuTextureUsage::ColorTarget) |
      static_cast<uint32_t>(PhGpuTextureUsage::Sampler)));
  if (!_impl->renderTarget->create()) {
    std::cerr << "Failed to create render target." << std::endl;
    return;
  }

  // Create depth target
  _impl->depthTarget = device->newTexture();
  _impl->depthTarget->setFormat(PhGpuTextureFormat::D24S8);
  _impl->depthTarget->setSize(_impl->renderWidth, _impl->renderHeight);
  _impl->depthTarget->setUsage(PhGpuTextureUsage::DepthStencilTarget);
  if (!_impl->depthTarget->create()) {
    std::cerr << "Failed to create depth target." << std::endl;
    return;
  }

  // Start root node and all children
  _impl->rootNode->start();

  // Call user hook
  onSceneStart();

  // Set state to running
  _impl->sceneState.store(SceneState::Running, std::memory_order_release);

  // Start thread if threaded mode is enabled
  if (_impl->threaded.load(std::memory_order_acquire)) {
    _impl->shouldStop.store(false, std::memory_order_release);
    _impl->sceneThread = std::make_unique<std::thread>(
        [this]() { this->sceneThreadLoop(); });
    std::cout << "Scene thread started." << std::endl;
  }

  std::cout << "Scene started successfully." << std::endl;
}

void PhScene::stop() {
  if (_impl->sceneState.load(std::memory_order_acquire) ==
      SceneState::Stopped) {
    return;
  }

  std::cout << "Stopping scene..." << std::endl;

  // Stop thread if running
  if (_impl->sceneThread && _impl->sceneThread->joinable()) {
    _impl->shouldStop.store(true, std::memory_order_release);
    _impl->sceneThread->join();
    _impl->sceneThread.reset();
    std::cout << "Scene thread stopped." << std::endl;
  }

  // Call user hook
  onSceneStop();

  // Stop root node and all children
  _impl->rootNode->stop();

  // Set state to stopped
  _impl->sceneState.store(SceneState::Stopped, std::memory_order_release);

  // Cleanup render targets
  _impl->renderTarget.reset();
  _impl->depthTarget.reset();

  std::cout << "Scene stopped." << std::endl;
}

void PhScene::update(double deltaTime) {
  if (_impl->sceneState.load(std::memory_order_acquire) !=
      SceneState::Running) {
    return;
  }

  // Update root node (propagates to children and components)
  _impl->rootNode->update(deltaTime);

  // Call user hook
  onSceneUpdate(deltaTime);
}

void PhScene::pause() {
  if (_impl->sceneState.load(std::memory_order_acquire) !=
      SceneState::Running) {
    return;
  }

  std::cout << "Pausing scene..." << std::endl;

  _impl->sceneState.store(SceneState::Paused, std::memory_order_release);

  onScenePause();

  std::cout << "Scene paused." << std::endl;
}

void PhScene::resume() {
  if (_impl->sceneState.load(std::memory_order_acquire) !=
      SceneState::Paused) {
    return;
  }

  std::cout << "Resuming scene..." << std::endl;

  _impl->sceneState.store(SceneState::Running, std::memory_order_release);

  onSceneResume();

  std::cout << "Scene resumed." << std::endl;
}

void PhScene::sceneThreadLoop() {
  // SDL3 high-precision timing
  uint64_t frequency = SDL_GetPerformanceFrequency();
  uint64_t lastTime = SDL_GetPerformanceCounter();
  _impl->startTime = lastTime;

  double accumulator = 0.0;

  while (!_impl->shouldStop.load(std::memory_order_acquire)) {
    // Check if paused or stopped
    auto state = _impl->sceneState.load(std::memory_order_acquire);
    if (state != SceneState::Running) {
      // Sleep when paused/stopped to avoid busy-wait
      SDL_Delay(16); // ~60Hz check rate
      lastTime = SDL_GetPerformanceCounter(); // Reset timing
      accumulator = 0.0;
      continue;
    }

    // Measure frame time with SDL3
    uint64_t currentTime = SDL_GetPerformanceCounter();
    double frameTime = static_cast<double>(currentTime - lastTime) /
                       static_cast<double>(frequency);
    lastTime = currentTime;

    // Clamp frame time to avoid spiral of death
    if (frameTime > 0.25) {
      frameTime = 0.25;
    }

    accumulator += frameTime;

    // Fixed timestep update loop
    while (accumulator >= _impl->fixedDeltaTime) {
      update(_impl->fixedDeltaTime);
      accumulator -= _impl->fixedDeltaTime;
    }

    // Render at variable rate
    renderFrame();

    // FPS limiting with SDL3
    limitFrameRateWithSDL(currentTime, frequency);
  }

  std::cout << "Scene thread loop exited." << std::endl;
}

void PhScene::renderFrame() {
  // Acquire graphics device
  auto *engine = &PhEngine::getInstance();
  auto *graphicsServer = engine->getServer<PhGraphicsServer>();
  if (!graphicsServer) {
    return;
  }

  auto *device = graphicsServer->getDevice();
  if (!device) {
    return;
  }

  // Acquire command buffer
  auto commandBuffer = device->acquireCommandBuffer();
  if (!commandBuffer || !commandBuffer->isValid()) {
    return;
  }

  // Begin render pass to off-screen render target
  PhGpuColorTargetInfo colorTarget{};
  colorTarget.texture = _impl->renderTarget.get();
  colorTarget.clearColor = PhColor(0.2f, 0.2f, 0.2f, 1.0f);
  colorTarget.clear = true;
  colorTarget.store = true;

  PhGpuDepthStencilTargetInfo depthTarget{};
  depthTarget.texture = _impl->depthTarget.get();
  depthTarget.clearDepth = 1.0f;
  depthTarget.clearStencil = 0;
  depthTarget.clearDepthEnabled = true;
  depthTarget.clearStencilEnabled = false;
  depthTarget.storeDepth = true;
  depthTarget.storeStencil = false;

  if (!commandBuffer->beginRenderPass(&colorTarget, 1, &depthTarget)) {
    return;
  }

  // Scene-specific rendering
  onSceneRender(*commandBuffer);

  commandBuffer->endRenderPass();
  commandBuffer->submit();

  // Write frame data to ring buffer (lock-free)
  // Note: GPU→CPU readback will be implemented in Phase 2
  // For now, we just increment frame count
  _impl->frameCount.fetch_add(1, std::memory_order_relaxed);
}

void PhScene::limitFrameRateWithSDL(uint64_t frameStart, uint64_t frequency) {
  float targetFPS = _impl->targetFPS.load(std::memory_order_relaxed);
  if (targetFPS <= 0.0f) {
    return; // No FPS limit
  }

  double targetFrameTime = 1.0 / static_cast<double>(targetFPS);
  uint64_t targetTicks =
      static_cast<uint64_t>(targetFrameTime * static_cast<double>(frequency));

  uint64_t currentTime = SDL_GetPerformanceCounter();
  uint64_t elapsed = currentTime - frameStart;

  if (elapsed < targetTicks) {
    uint64_t remaining = targetTicks - elapsed;

    // Sleep for most of the remaining time (leave 1ms for spin-wait)
    uint64_t oneMs = frequency / 1000;
    if (remaining > oneMs) {
      uint32_t sleepMs = static_cast<uint32_t>(
          ((remaining - oneMs) * 1000) / frequency);
      if (sleepMs > 0) {
        SDL_Delay(sleepMs);
      }
    }

    // Spin-wait for remaining time (high precision)
    while (SDL_GetPerformanceCounter() - frameStart < targetTicks) {
      // Busy-wait
    }
  }

  // Update FPS counter
  uint64_t frameEnd = SDL_GetPerformanceCounter();
  double totalFrameTime = static_cast<double>(frameEnd - frameStart) /
                          static_cast<double>(frequency);
  _impl->currentFPS.store(
      static_cast<float>(1.0 / totalFrameTime),
      std::memory_order_relaxed);
}

void PhScene::setThreaded(bool threaded) {
  _impl->threaded.store(threaded, std::memory_order_release);
}

bool PhScene::isThreaded() const {
  return _impl->threaded.load(std::memory_order_acquire);
}

void PhScene::setTargetFPS(float fps) {
  _impl->targetFPS.store(fps, std::memory_order_release);
}

float PhScene::getTargetFPS() const {
  return _impl->targetFPS.load(std::memory_order_acquire);
}

float PhScene::getCurrentFPS() const {
  return _impl->currentFPS.load(std::memory_order_acquire);
}

PhNode *PhScene::getRootNode() { return _impl->rootNode.get(); }

const PhNode *PhScene::getRootNode() const { return _impl->rootNode.get(); }

PhGpuTexture *PhScene::getRenderTarget() { return _impl->renderTarget.get(); }

void PhScene::setRenderTargetSize(uint32_t width, uint32_t height) {
  _impl->renderWidth = width;
  _impl->renderHeight = height;

  // Recreate render targets if scene is running
  if (_impl->sceneState.load(std::memory_order_acquire) !=
          SceneState::Stopped &&
      _impl->renderTarget) {
    // TODO: Implement render target resize
    std::cerr << "Render target resize not yet implemented." << std::endl;
  }
}

uint32_t PhScene::getRenderTargetWidth() const { return _impl->renderWidth; }

uint32_t PhScene::getRenderTargetHeight() const { return _impl->renderHeight; }

PhScene::SceneType PhScene::getSceneType() const { return _impl->sceneType; }

PhScene::SceneState PhScene::getSceneState() const {
  return _impl->sceneState.load(std::memory_order_acquire);
}

void PhScene::setVSyncEnabled(bool enabled) {
  _impl->vsyncEnabled.store(enabled, std::memory_order_release);
}

bool PhScene::isVSyncEnabled() const {
  return _impl->vsyncEnabled.load(std::memory_order_acquire);
}

bool PhScene::readFrameData(std::vector<uint8_t> &outPixels,
                             uint32_t &outWidth, uint32_t &outHeight) {
  auto *impl = _impl.get();

  size_t readIdx = impl->readIndex.load(std::memory_order_acquire);
  size_t writeIdx = impl->writeIndex.load(std::memory_order_acquire);

  // Check if buffer is empty
  if (readIdx == writeIdx) {
    return false; // No new frame available
  }

  auto &frameData = impl->frameRingBuffer[readIdx];

  // Check if frame is ready (acquire semantic)
  if (!frameData.ready.load(std::memory_order_acquire)) {
    return false;
  }

  // Copy frame data
  outPixels = frameData.pixelData;
  outWidth = frameData.width;
  outHeight = frameData.height;

  // Mark frame as consumed
  frameData.ready.store(false, std::memory_order_release);

  // Advance read index
  size_t nextReadIdx = (readIdx + 1) % Impl::RING_BUFFER_SIZE;
  impl->readIndex.store(nextReadIdx, std::memory_order_release);

  return true;
}

// Protected methods for derived classes
void PhScene::onSceneStart() {
  // Default implementation (empty)
}

void PhScene::onSceneStop() {
  // Default implementation (empty)
}

void PhScene::onScenePause() {
  // Default implementation (empty)
}

void PhScene::onSceneResume() {
  // Default implementation (empty)
}

void PhScene::onSceneUpdate(double deltaTime) {
  // Default implementation (empty)
}

void PhScene::onSceneRender(PhGpuCommandBuffer &commandBuffer) {
  // Default implementation (empty)
}

void PhScene::setSceneState(SceneState state) {
  _impl->sceneState.store(state, std::memory_order_release);
}

void PhScene::setCurrentFPS(float fps) {
  _impl->currentFPS.store(fps, std::memory_order_release);
}

void PhScene::incrementFrameCount() {
  _impl->frameCount.fetch_add(1, std::memory_order_relaxed);
}
