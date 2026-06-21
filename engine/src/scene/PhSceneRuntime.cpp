#include "PhSceneRuntime.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhEngine.hpp"
#include "PhEventQueue.hpp"
#include "PhEventServer.hpp"
#include "PhNode3d.hpp"
#include "PhPropertyEditSession.hpp"
#include "PhScene.hpp"
#include "PhScene2d.hpp"
#include "PhScene2dRenderer.hpp"
#include "PhScene3d.hpp"
#include "PhScene3dRenderer.hpp"
#include "PhSceneObjectDirectory.hpp"
#include <SDL3/SDL.h>
#include <atomic>
#include <cstring>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {
std::mutex &runtimeGpuRenderMutex() {
  static std::mutex mutex;
  return mutex;
}

struct RuntimeViewportRenderState {
  PhSceneRenderRequest request;
  PhScene2dRenderer renderer2d;
  PhScene3dRenderer renderer3d;
  std::shared_ptr<const PhSceneRenderFrame> latestFrame;
  uint64_t nextFrameIndex = 1;
};

std::shared_ptr<const PhSceneRenderFrame>
makeFrame(const PhSceneRenderRequest &request, uint64_t frameIndex,
          const PhImage &image) {
  if (!image.isValid())
    return nullptr;
  auto frame = std::make_shared<PhSceneRenderFrame>();
  frame->viewportId = request.viewportId;
  frame->frameIndex = frameIndex;
  frame->width = image.width();
  frame->height = image.height();
  const size_t bytes = image.totalBytes();
  frame->rgba.resize(bytes);
  std::memcpy(frame->rgba.data(), image.data(), bytes);
  return frame;
}

template <class T>
T *findSceneObjectById(PhScene &scene, const std::string &id) {
  return dynamic_cast<T *>(scene.findObjectById(id));
}
} // namespace

struct PhSceneRuntime::Impl {
  enum class Control { Pause, Resume };

  std::shared_ptr<PhScene> scene;
  PhEventQueue eventQueue;
  std::mutex taskMutex;
  std::vector<PhSceneRuntime::Task> pendingTasks;
  std::vector<PhSceneRuntime::Task> processingTasks;
  std::unordered_map<uint64_t, PhPropertyEditSession> propertyEditSessions;
  std::mutex controlMutex;
  std::vector<Control> pendingControls;

  std::unique_ptr<std::thread> thread;
  mutable std::mutex threadIdentityMutex;
  std::thread::id runtimeThreadId;
  std::atomic<bool> shouldStop{false};
  std::atomic<bool> threaded{false};
  std::atomic<bool> started{false};

  std::atomic<float> targetFPS{60.0f};
  std::atomic<float> currentFPS{0.0f};

  mutable std::mutex renderMutex;
  std::unordered_map<uint64_t, RuntimeViewportRenderState> renderStates;
  mutable std::mutex lifecycleMutex;
  PhSceneLifecycleSnapshot lifecycleSnapshot;
  mutable std::mutex objectDirectoryMutex;
  std::shared_ptr<const PhSceneObjectDirectory> latestObjectDirectory;

  uint64_t tickLastTime = 0;
  double tickAccumulator = 0.0;
};

PhSceneRuntime::PhSceneRuntime(std::shared_ptr<PhScene> scene)
    : _impl(std::make_unique<Impl>()) {
  _impl->scene = std::move(scene);
  if (_impl->scene)
    if (auto *es = PhEngine::getInstance().getSubsystem<PhEventServer>())
      es->registerQueue(_impl->scene.get(), &_impl->eventQueue);
  refreshLifecycleSnapshot();
  publishObjectDirectory();
}

PhSceneRuntime::~PhSceneRuntime() {
  stop();
  if (_impl->scene)
    if (auto *es = PhEngine::getInstance().getSubsystem<PhEventServer>())
      es->unregisterQueue(_impl->scene.get(), &_impl->eventQueue);
}

void PhSceneRuntime::start() {
  if (!_impl->scene)
    return;
  if (_impl->started.exchange(true, std::memory_order_acq_rel))
    return;

  if (_impl->threaded.load(std::memory_order_acquire)) {
    _impl->shouldStop.store(false, std::memory_order_release);
    _impl->thread =
        std::make_unique<std::thread>([this]() { this->loopThread(); });
  } else {
    _impl->scene->start();
    refreshLifecycleSnapshot();
    publishObjectDirectory();
  }
}

void PhSceneRuntime::stop() {
  const bool wasStarted =
      _impl->started.exchange(false, std::memory_order_acq_rel);

  if (wasStarted && _impl->thread && _impl->thread->joinable()) {
    _impl->shouldStop.store(true, std::memory_order_release);
    _impl->thread->join();
    _impl->thread.reset();
  }

  if (_impl->scene &&
      _impl->scene->getSceneState() != PhScene::SceneState::Stopped)
    _impl->scene->stop();
  refreshLifecycleSnapshot();
  publishObjectDirectory();
}

void PhSceneRuntime::load() {
  runTaskSync([](PhScene &scene) { scene.load(); });
}

void PhSceneRuntime::unload() {
  runTaskSync([](PhScene &scene) { scene.unload(); });
}

void PhSceneRuntime::pause() {
  if (!_impl->scene)
    return;
  if (_impl->threaded.load(std::memory_order_acquire)) {
    std::lock_guard lock(_impl->controlMutex);
    _impl->pendingControls.push_back(Impl::Control::Pause);
  } else {
    _impl->scene->pause();
    refreshLifecycleSnapshot();
  }
}

void PhSceneRuntime::resume() {
  if (!_impl->scene)
    return;
  if (_impl->threaded.load(std::memory_order_acquire)) {
    std::lock_guard lock(_impl->controlMutex);
    _impl->pendingControls.push_back(Impl::Control::Resume);
  } else {
    _impl->scene->resume();
    refreshLifecycleSnapshot();
  }
}

void PhSceneRuntime::setThreaded(bool threaded) {
  if (_impl->started.load(std::memory_order_acquire))
    return;
  _impl->threaded.store(threaded, std::memory_order_release);
}

bool PhSceneRuntime::isThreaded() const {
  return _impl->threaded.load(std::memory_order_acquire);
}

void PhSceneRuntime::setTargetFPS(float fps) {
  _impl->targetFPS.store(fps, std::memory_order_release);
}

float PhSceneRuntime::getTargetFPS() const {
  return _impl->targetFPS.load(std::memory_order_acquire);
}

float PhSceneRuntime::getCurrentFPS() const {
  return _impl->currentFPS.load(std::memory_order_acquire);
}

void PhSceneRuntime::loopThread() {
  {
    std::lock_guard lock(_impl->threadIdentityMutex);
    _impl->runtimeThreadId = std::this_thread::get_id();
  }

  const uint64_t frequency = SDL_GetPerformanceFrequency();
  uint64_t lastTime = SDL_GetPerformanceCounter();
  _impl->scene->start();
  refreshLifecycleSnapshot();

  while (!_impl->shouldStop.load(std::memory_order_acquire)) {
    const uint64_t now = SDL_GetPerformanceCounter();
    double frameTime =
        static_cast<double>(now - lastTime) / static_cast<double>(frequency);
    lastTime = now;
    if (frameTime > 0.25)
      frameTime = 0.25;

    stepRuntime(frameTime);

    // Pace the update thread to the target rate. Work in nanoseconds and use a
    // high-resolution wait: SDL_Delay(ms) truncates to whole milliseconds and
    // snaps to the OS scheduler granularity, so e.g. a 16.6ms frame degrades to
    // ~15.6ms/jitter. SDL_DelayPrecise hits the target without that rounding.
    const float target = _impl->targetFPS.load(std::memory_order_relaxed);
    if (target > 0.0f) {
      const uint64_t targetTicks = static_cast<uint64_t>(
          static_cast<double>(frequency) / static_cast<double>(target));
      const uint64_t elapsed = SDL_GetPerformanceCounter() - now;
      if (elapsed < targetTicks) {
        const uint64_t sleepNs =
            ((targetTicks - elapsed) * 1'000'000'000ull) / frequency;
        if (sleepNs > 0)
          SDL_DelayPrecise(sleepNs);
      }
    }

    const double total =
        static_cast<double>(SDL_GetPerformanceCounter() - now) /
        static_cast<double>(frequency);
    if (total > 0.0)
      _impl->currentFPS.store(static_cast<float>(1.0 / total),
                              std::memory_order_relaxed);
  }

  if (_impl->scene->getSceneState() != PhScene::SceneState::Stopped)
    _impl->scene->stop();
  refreshLifecycleSnapshot();

  {
    std::lock_guard lock(_impl->threadIdentityMutex);
    _impl->runtimeThreadId = {};
  }
}

void PhSceneRuntime::stepRuntime(double frameTime) {
  constexpr double fixedDt = 1.0 / 60.0;

  std::vector<Impl::Control> controls;
  {
    std::lock_guard lock(_impl->controlMutex);
    controls.swap(_impl->pendingControls);
  }
  for (const auto control : controls) {
    if (control == Impl::Control::Pause)
      _impl->scene->pause();
    else
      _impl->scene->resume();
  }

  {
    std::lock_guard lock(_impl->taskMutex);
    _impl->pendingTasks.swap(_impl->processingTasks);
  }
  for (auto &task : _impl->processingTasks)
    if (task)
      task(*_impl->scene);
  _impl->processingTasks.clear();

  _impl->eventQueue.drain(
      [this](const PhEventEnvelope &e) { _impl->scene->onSceneEvent(e); });

  const bool running =
      _impl->scene->getSceneState() == PhScene::SceneState::Running;
  if (!running) {
    _impl->tickAccumulator = 0.0;
  } else {
    _impl->tickAccumulator += frameTime;
    while (_impl->tickAccumulator >= fixedDt) {
      _impl->scene->update(fixedDt);
      _impl->tickAccumulator -= fixedDt;
    }
  }

  std::vector<PhSceneRenderRequest> requests;
  {
    std::lock_guard lock(_impl->renderMutex);
    requests.reserve(_impl->renderStates.size());
    for (const auto &[_, state] : _impl->renderStates)
      if (state.request.enabled)
        requests.push_back(state.request);
  }

  for (const auto &request : requests) {
    if (request.viewportId == 0 || request.width <= 0 || request.height <= 0)
      continue;

    std::shared_ptr<const PhSceneRenderFrame> frame;
    uint64_t frameIndex = 0;
    {
      std::lock_guard lock(_impl->renderMutex);
      std::lock_guard gpuLock(runtimeGpuRenderMutex());
      auto &state = _impl->renderStates[request.viewportId];
      frameIndex = state.nextFrameIndex++;

      if (auto *scene2d = dynamic_cast<PhScene2d *>(_impl->scene.get())) {
        scene2d->updateTextures();
        state.renderer2d.setSize(request.width, request.height);
        state.renderer2d.setClearColor(scene2d->getClearColor());
        if (state.renderer2d.render(*scene2d)) {
          if (const PhImage *image = state.renderer2d.image())
            frame = makeFrame(request, frameIndex, *image);
        }
      } else if (auto *scene3d =
                     dynamic_cast<PhScene3d *>(_impl->scene.get())) {
        auto *camera = findSceneObjectById<PhCameraComponent3d>(
            *scene3d, request.cameraId);
        if (camera) {
          std::vector<PhNode3d *> selectedNodes;
          selectedNodes.reserve(request.selectedObjectIds.size());
          for (const auto &id : request.selectedObjectIds)
            if (auto *node = findSceneObjectById<PhNode3d>(*scene3d, id))
              selectedNodes.push_back(node);

          state.renderer3d.setSize(request.width, request.height);
          state.renderer3d.setClearColor(request.clearColor);
          const bool ok = request.editorView
                              ? state.renderer3d.renderEditor(*scene3d, *camera,
                                                              selectedNodes)
                              : state.renderer3d.render(*scene3d);
          if (ok) {
            if (const PhImage *image = state.renderer3d.image())
              frame = makeFrame(request, frameIndex, *image);
          }
        }
      }

      if (frame)
        state.latestFrame = frame;
    }
  }

  _impl->scene->flushPendingDeletions();
  refreshLifecycleSnapshot();
  publishObjectDirectory();
}

void PhSceneRuntime::update() {
  if (_impl->threaded.load(std::memory_order_acquire))
    return;
  if (!_impl->scene)
    return;

  const uint64_t frequency = SDL_GetPerformanceFrequency();
  const uint64_t now = SDL_GetPerformanceCounter();

  if (_impl->tickLastTime == 0) {
    _impl->tickLastTime = now;
    stepRuntime(0.0);
    return;
  }

  double frameTime = static_cast<double>(now - _impl->tickLastTime) /
                     static_cast<double>(frequency);
  _impl->tickLastTime = now;
  if (frameTime > 0.25)
    frameTime = 0.25;

  stepRuntime(frameTime);
}

void PhSceneRuntime::flush() { update(); }

void PhSceneRuntime::postEvent(PhEventEnvelope event) {
  _impl->eventQueue.enqueue(std::move(event));
}

void PhSceneRuntime::postTask(Task task) {
  if (!task)
    return;
  std::lock_guard lock(_impl->taskMutex);
  _impl->pendingTasks.push_back(std::move(task));
}

bool PhSceneRuntime::runTaskSync(Task task) {
  if (!task || !_impl->scene)
    return false;

  const bool threaded = _impl->threaded.load(std::memory_order_acquire);
  const bool started = _impl->started.load(std::memory_order_acquire);
  if (threaded && started) {
    bool onRuntimeThread = false;
    {
      std::lock_guard lock(_impl->threadIdentityMutex);
      onRuntimeThread = _impl->runtimeThreadId == std::this_thread::get_id();
    }
    if (onRuntimeThread) {
      task(*_impl->scene);
      refreshLifecycleSnapshot();
      publishObjectDirectory();
      return true;
    }

    auto done = std::make_shared<std::promise<void>>();
    auto future = done->get_future();
    postTask([this, task = std::move(task), done](PhScene &scene) mutable {
      task(scene);
      refreshLifecycleSnapshot();
      publishObjectDirectory();
      done->set_value();
    });
    future.wait();
    return true;
  }

  if (threaded) {
    task(*_impl->scene);
    refreshLifecycleSnapshot();
    publishObjectDirectory();
    return true;
  }

  postTask(std::move(task));
  flush();
  return true;
}

void PhSceneRuntime::beginPropertyEdit(uint64_t sessionId) {
  if (sessionId == 0)
    return;
  postTask([this, sessionId](PhScene &) {
    _impl->propertyEditSessions[sessionId].begin();
  });
}

void PhSceneRuntime::postPropertyEdit(uint64_t sessionId,
                                      PropertyEditBuilder builder,
                                      PhCommandServer *commandServer) {
  if (!builder)
    return;
  postTask([this, sessionId, builder = std::move(builder),
            commandServer](PhScene &scene) mutable {
    auto edit = builder(scene);
    if (!edit)
      return;
    auto *resolvedTarget = edit->target.get();
    if (!resolvedTarget)
      return;

    if (sessionId != 0) {
      _impl->propertyEditSessions[sessionId].apply(
          commandServer, resolvedTarget, edit->name, std::move(edit->value));
      return;
    }

    PhPropertyEditSession session;
    session.apply(commandServer, resolvedTarget, std::move(edit->name),
                  std::move(edit->value));
  });
}

void PhSceneRuntime::applyPropertyEdit(uint64_t sessionId,
                                       PhRef<PhObject> target, std::string name,
                                       PhVariant value,
                                       PhCommandServer *commandServer) {
  postPropertyEdit(
      sessionId,
      [target = std::move(target), name = std::move(name),
       value = std::move(value)](
          PhScene &) mutable -> std::optional<PhScenePropertyEdit> {
        if (!target.get())
          return std::nullopt;
        return PhScenePropertyEdit{std::move(target), std::move(name),
                                   std::move(value)};
      },
      commandServer);
}

void PhSceneRuntime::endPropertyEdit(uint64_t sessionId,
                                     PhCommandServer *commandServer) {
  if (sessionId == 0)
    return;
  postTask([this, sessionId, commandServer](PhScene &) {
    auto it = _impl->propertyEditSessions.find(sessionId);
    if (it == _impl->propertyEditSessions.end())
      return;
    it->second.end(commandServer);
    if (!it->second.active())
      _impl->propertyEditSessions.erase(it);
  });
}

void PhSceneRuntime::setRenderRequest(PhSceneRenderRequest request) {
  if (request.viewportId == 0)
    return;
  std::lock_guard lock(_impl->renderMutex);
  auto &state = _impl->renderStates[request.viewportId];
  state.request = std::move(request);
}

void PhSceneRuntime::removeRenderRequest(uint64_t viewportId) {
  std::lock_guard lock(_impl->renderMutex);
  _impl->renderStates.erase(viewportId);
}

std::shared_ptr<const PhSceneRenderFrame>
PhSceneRuntime::latestFrame(uint64_t viewportId) const {
  std::lock_guard lock(_impl->renderMutex);
  auto it = _impl->renderStates.find(viewportId);
  return it != _impl->renderStates.end() ? it->second.latestFrame : nullptr;
}

std::shared_ptr<const PhSceneObjectDirectory>
PhSceneRuntime::latestObjectDirectory() const {
  std::lock_guard lock(_impl->objectDirectoryMutex);
  return _impl->latestObjectDirectory;
}

PhSceneLifecycleSnapshot PhSceneRuntime::lifecycleSnapshot() const {
  std::lock_guard lock(_impl->lifecycleMutex);
  return _impl->lifecycleSnapshot;
}

void PhSceneRuntime::refreshLifecycleSnapshot() {
  PhSceneLifecycleSnapshot snapshot;
  if (_impl->scene) {
    snapshot.sceneId = _impl->scene->getId();
    snapshot.sceneType = _impl->scene->getSceneType();
    snapshot.sceneState = _impl->scene->getSceneState();
    snapshot.loaded = _impl->scene->isLoaded();
    snapshot.autoStart = _impl->scene->autoStart();
  }
  std::lock_guard lock(_impl->lifecycleMutex);
  _impl->lifecycleSnapshot = std::move(snapshot);
}

void PhSceneRuntime::publishObjectDirectory() {
  if (!_impl->scene)
    return;
  auto directory = std::make_shared<PhSceneObjectDirectory>(
      buildSceneObjectDirectory(*_impl->scene));
  std::lock_guard lock(_impl->objectDirectoryMutex);
  _impl->latestObjectDirectory = std::move(directory);
}
