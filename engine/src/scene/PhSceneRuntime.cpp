#include "PhSceneRuntime.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhCanvasComponent2d.hpp"
#include "PhEngine.hpp"
#include "PhEventQueue.hpp"
#include "PhEventServer.hpp"
#include "PhGpuServer.hpp"
#include "PhImage.hpp"
#include "PhLog.hpp"
#include "PhNode2d.hpp"
#include "PhNode3d.hpp"
#include "PhPhysicsServer.hpp"
#include "PhPhysicsWorld.hpp"
#include "PhPhysicsWorldComponent3d.hpp"
#include "PhPropertyEditSession.hpp"
#include "PhScene.hpp"
#include "PhScene2d.hpp"
#include "PhScene2dRenderer.hpp"
#include "PhScene3d.hpp"
#include "PhScene3dArchive.hpp"
#include "PhScene3dRenderer.hpp"
#include "PhSceneObjectDirectory.hpp"
#include "PhThread.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

std::mutex &PhSceneRuntime::gpuRenderMutex() {
  // The GPU submission lock lives on PhGpuServer now; kept here as an alias so
  // scene-side callers need not reach into the GPU layer.
  return PhGpuServer::renderMutex();
}

namespace {
struct RuntimeViewportRenderState {
  PhSceneRenderRequest request;
  PhScene2dRenderer renderer2d;
  PhScene3dRenderer renderer3d;
  std::shared_ptr<const PhSceneRenderFrame> latestFrame;
  std::shared_ptr<const PhSceneRenderGpuFrame> latestGpuFrame;
  uint64_t nextFrameIndex = 1;
  PhSceneRenderRequest lastRenderedRequest;
  bool hasRenderedFrame = false;
  // Set by removeRenderRequest from any thread; the runtime thread does the
  // actual erase at the top of its render section.
  bool removePending = false;
};

// Whether two requests would produce the same image, so an unchanged static
// scene can reuse its last frame instead of re-rendering + reading back.
bool sameRenderOutput(const PhSceneRenderRequest &a,
                      const PhSceneRenderRequest &b) {
  return a.width == b.width && a.height == b.height &&
         a.clearColor == b.clearColor && a.cameraId == b.cameraId &&
         a.editorView == b.editorView &&
         a.selectedObjectIds == b.selectedObjectIds &&
         a.canvasId == b.canvasId && a.gpuFrame == b.gpuFrame;
}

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

// Result of one off-thread solve: the poses to apply plus how much sim time it
// actually advanced (a real-time catch-up burst may run several sub-ticks).
struct StepResult {
  PhPhysicsWriteBack writeBack;
  double simDt = 0.0;
};
} // namespace

struct PhSceneRuntime::Impl {
  // The threaded loop is kept running by `threaded`/`loopRunning`, independent
  // of scene play state, so an opened-but-stopped scene still renders and
  // processes editor work.
  std::shared_ptr<PhScene> scene;
  PhEventQueue eventQueue;
  std::mutex taskMutex;
  std::vector<PhSceneRuntime::Task> pendingTasks;
  std::vector<PhSceneRuntime::Task> processingTasks;
  std::unordered_map<uint64_t, PhPropertyEditSession> propertyEditSessions;

  std::jthread thread;
  mutable std::mutex threadIdentityMutex;
  std::thread::id runtimeThreadId;
  std::atomic<bool> threaded{false};
  std::atomic<bool> loopRunning{false};

  std::atomic<float> currentFPS{0.0f};

  mutable std::mutex renderMutex;
  std::unordered_map<uint64_t, RuntimeViewportRenderState> renderStates;
  mutable std::mutex lifecycleMutex;
  PhSceneLifecycleSnapshot lifecycleSnapshot;
  mutable std::mutex objectDirectoryMutex;
  std::shared_ptr<const PhSceneObjectDirectory> latestObjectDirectory;
  // One live solver per PhPhysicsWorldComponent3d, keyed by its object id.
  struct PhysicsWorldState {
    std::unique_ptr<PhPhysicsWorld> world;
    std::string backendName;
    // In-flight physics step (sync+step+writeBack, which touch only the world).
    // Kept off the runtime thread so a heavy solve doesn't block rendering; at
    // most one is outstanding, and it is always awaited before the world dies.
    std::future<StepResult> future;
    // Real-time sync (MuJoCo simulate style): step the sim toward wall time; if
    // it falls too far behind (a solve heavier than real time), re-sync so it
    // runs in slow motion instead of spiralling.
    double simTime = 0.0;       // sim seconds advanced by completed steps
    double syncSimTime = 0.0;   // simTime at the last (re)sync
    uint64_t syncWallTick = 0;  // wall clock at the last (re)sync (0 = resync)
    double pendingSimDt = 0.0;  // sim seconds the in-flight solve targets
  };
  std::unordered_map<std::string, PhysicsWorldState> physicsWorlds;
  std::unordered_set<std::string> warnedPhysics;
  // Scene state as of the last Stopped -> Running transition. Play is a
  // non-destructive overlay: stopping rewinds the scene to this. The ref table
  // holds the resources the baseline points at, so restore reconnects the very
  // same instances even when they were never published to a server.
  std::optional<PhArchive> playBaseline;
  PhArchiveRefTable playBaselineRefs;

  uint64_t tickLastTime = 0;
  double tickAccumulator = 0.0;

  // Rolling per-phase timing for the running loop, logged periodically so a slow
  // frame's cost can be attributed (physics vs render vs directory publish).
  double profPhysicsMs = 0.0;
  double profRenderMs = 0.0;
  double profPublishMs = 0.0;
  int profFrames = 0;

  // Fixed-timestep interpolation: the last two world poses per dynamic body, so
  // a rendered frame shows a smooth blend between physics steps instead of the
  // raw stepped (and, under load, sub-rate) state. Keyed by node id; only
  // bodies the physics writes back (dynamic ones) appear here, so writing the
  // interpolated pose back to the node never feeds into the solver.
  struct BodyPoseInterp {
    PhTransformf prev;
    PhTransformf curr;
    bool hasPrev = false;
  };
  std::unordered_map<std::string, BodyPoseInterp> bodyInterp;
  // Interpolation clock: physics results arrive asynchronously (a heavy solve
  // spans several render frames), so the blend factor is driven by wall time
  // since the last result over the smoothed interval between results -- not by
  // the fixed timestep, which would oscillate 0..1 each frame and jitter.
  uint64_t interpLastConsumeTick = 0;
  double interpIntervalSec = 1.0 / 60.0;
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
  setThreaded(false); // join the loop thread if running
  if (_impl->scene &&
      _impl->scene->getSceneState() != PhScene::SceneState::Stopped)
    _impl->scene->stop();
  if (_impl->scene)
    if (auto *es = PhEngine::getInstance().getSubsystem<PhEventServer>())
      es->unregisterQueue(_impl->scene.get(), &_impl->eventQueue);
}

// Apply a play-state control, waiting for the runtime thread when threaded.
// Play state has to be observable the moment this returns: callers read it back
// immediately (the outliner refreshes its transport buttons, and gates pause on
// the scene being Running), so a queued control would leave them acting on the
// previous state.
bool PhSceneRuntime::postControl(Control control) {
  if (!_impl->scene)
    return false;
  if (_impl->threaded.load(std::memory_order_acquire))
    return runTaskSync([this, control](PhScene &) { applyControl(control); });

  applyControl(control);
  refreshLifecycleSnapshot();
  publishObjectDirectory();
  return true;
}

// Play-session baseline. Only 3D scenes simulate today; 2D and graph scenes
// keep their state until they grow a comparable in-place restore.
void PhSceneRuntime::capturePlayBaseline() {
  _impl->playBaseline.reset();
  _impl->playBaselineRefs.clear();
  if (auto *scene3d = dynamic_cast<PhScene3d *>(_impl->scene.get()))
    _impl->playBaseline =
        PhScene3dArchive::saveScene(*scene3d, &_impl->playBaselineRefs);
}

void PhSceneRuntime::restorePlayBaseline() {
  if (!_impl->playBaseline)
    return;
  if (auto *scene3d = dynamic_cast<PhScene3d *>(_impl->scene.get()))
    PhScene3dArchive::restoreScene(*scene3d, *_impl->playBaseline,
                                   &_impl->playBaselineRefs);
  _impl->playBaseline.reset();
  _impl->playBaselineRefs.clear();
}

// Strip what this backend cannot simulate, saying so once per world and
// feature. Handing a provider constraints it does not implement is worse than
// dropping them: the scene loads and then quietly behaves as if the model had
// no joints at all.
void PhSceneRuntime::dropUnsupported(PhPhysicsSceneSnapshot &snapshot,
                                     const PhPhysicsCapabilities &capabilities,
                                     const std::string &worldId,
                                     const std::string &worldName,
                                     const std::string &backendName) {
  auto drop = [&](PhPhysicsFeature feature, auto &items) {
    if (items.empty() || capabilities.supports(feature))
      return;
    const std::string key = worldId + "/" + phPhysicsFeatureName(feature);
    if (_impl->warnedPhysics.insert(key).second)
      PH_LOG_WARN(
          "PhSceneRuntime: backend '{}' does not support {}; {} of them "
          "in physics world '{}' are ignored",
          backendName, phPhysicsFeatureName(feature), items.size(), worldName);
    items.clear();
  };

  drop(PhPhysicsFeature::Joints, snapshot.joints);
  drop(PhPhysicsFeature::Actuators, snapshot.actuators);
  drop(PhPhysicsFeature::Tendons, snapshot.tendons);

  if (!capabilities.supports(PhPhysicsFeature::Triggers)) {
    std::vector<PhPhysicsColliderDesc> triggers;
    for (auto &collider : snapshot.colliders)
      if (collider.trigger)
        triggers.push_back(collider);
    // Keeping them would turn pass-through volumes into solid obstacles.
    drop(PhPhysicsFeature::Triggers, triggers);
    std::erase_if(snapshot.colliders,
                  [](const auto &collider) { return collider.trigger; });
  }
}

// One simulation tick: scene update followed by the physics world it drives.
// Both the running loop and a single manual step go through here, so stepping a
// paused scene advances physics exactly as playing it would.
void PhSceneRuntime::tickSimulation(double fixedDt, bool async) {
  _impl->scene->step(fixedDt);

  auto *scene3d = dynamic_cast<PhScene3d *>(_impl->scene.get());
  if (!scene3d)
    return;

  const auto worlds = scene3d->getPhysicsWorlds();
  if (worlds.empty()) {
    _impl->physicsWorlds.clear();
    _impl->warnedPhysics.clear();
    return;
  }

  auto *physicsServer = PhEngine::getInstance().getSubsystem<PhPhysicsServer>();
  if (!physicsServer)
    return;

  // Drop solvers whose world component is gone. (Each state's std::async future
  // blocks in its destructor, and is declared after its world, so an in-flight
  // solve finishes before the world it uses is torn down -- here and on stop.)
  std::unordered_set<std::string> live;
  for (const auto *world : worlds)
    live.insert(world->getId());
  std::erase_if(_impl->physicsWorlds, [&live](const auto &entry) {
    return !live.contains(entry.first);
  });

  // Apply a solved step to the scene (runtime thread) and to the interpolation
  // targets: the pose just applied is "current", the prior "current" is "prev".
  auto applyResult = [&](const PhPhysicsWriteBack &writeBack) {
    scene3d->applyPhysicsWriteBack(writeBack);
    for (const auto &body : writeBack.bodies) {
      if (!body.hasTransform || !body.transformIsWorld)
        continue;
      auto &interp = _impl->bodyInterp[body.nodeId];
      interp.prev = interp.hasPrev ? interp.curr : body.worldTransform;
      interp.curr = body.worldTransform;
      interp.hasPrev = true;
    }
    // Reset the interpolation clock and track how long between results, so the
    // blend advances smoothly across the (possibly multi-frame) solve interval.
    const uint64_t now = SDL_GetPerformanceCounter();
    if (_impl->interpLastConsumeTick != 0) {
      const double dt = static_cast<double>(now - _impl->interpLastConsumeTick) /
                        static_cast<double>(SDL_GetPerformanceFrequency());
      if (dt > 0.0)
        _impl->interpIntervalSec =
            0.85 * _impl->interpIntervalSec + 0.15 * dt; // smoothed
    }
    _impl->interpLastConsumeTick = now;
  };

  for (const auto *world : worlds) {
    const std::string requested = world->getProviderName();
    PhPhysicsProvider *provider = requested.empty()
                                      ? physicsServer->getDefaultProvider()
                                      : physicsServer->getProvider(requested);
    if (!provider) {
      // Named backends come from plugins, so a scene can outlive the plugin
      // that ran it. Say so once instead of silently not simulating.
      if (_impl->warnedPhysics.insert(world->getId()).second)
        PH_LOG_WARN("PhSceneRuntime: physics world '{}' asks for backend '{}', "
                    "which is not registered -- it will not simulate",
                    world->getName(), requested);
      continue;
    }

    // Compare against the resolved name: an empty request follows the default
    // provider, which can change under us.
    const std::string backendName = provider->name();
    PhPhysicsSceneSnapshot snapshot = scene3d->buildPhysicsSnapshot(world);
    dropUnsupported(snapshot, provider->capabilities(), world->getId(),
                    world->getName(), backendName);

    auto &state = _impl->physicsWorlds[world->getId()];

    // Consume the previous off-thread step if it has finished.
    if (state.future.valid() &&
        state.future.wait_for(std::chrono::seconds(0)) ==
            std::future_status::ready) {
      StepResult result = state.future.get();
      state.simTime += result.simDt;
      state.pendingSimDt = 0.0;
      applyResult(result.writeBack);
    }

    // Create the world (or swap backends). A pending solve belongs to the old
    // world, so finish it before replacing the world out from under it.
    if (!state.world || state.backendName != backendName) {
      if (state.future.valid())
        state.future.wait();
      state.world = provider->createWorld(snapshot.world);
      state.backendName = backendName;
    }
    if (!state.world)
      continue;

    // Launch the next step off the runtime thread while the world is idle, so a
    // heavy solve overlaps rendering instead of blocking it. syncFromScene
    // rebuilds the model when the topology changed, so it subsumes rebuild().
    // The task touches only the world -- never the scene -- so no data races the
    // runtime thread's snapshot build / writeback apply.
    if (!state.future.valid()) {
      const int substeps = std::max(1, snapshot.world.substeps);
      const double subDt = fixedDt / static_cast<double>(substeps);

      // Real-time sync: how many fixed ticks to run so the sim tracks wall time.
      // Re-sync (dropping accrued lag) when it has fallen a bounded amount
      // behind, so a solve heavier than real time degrades to smooth slow motion
      // rather than an ever-growing backlog. A manual step always runs exactly
      // one tick.
      int ticks = 1;
      if (async) {
        const double freq =
            static_cast<double>(SDL_GetPerformanceFrequency());
        const uint64_t nowTick = SDL_GetPerformanceCounter();
        const double elapsedCpu =
            state.syncWallTick == 0
                ? 0.0
                : static_cast<double>(nowTick - state.syncWallTick) / freq;
        const double elapsedSim = state.simTime - state.syncSimTime;
        constexpr double kMisalign = 0.1; // seconds of drift before re-sync
        if (state.syncWallTick == 0 ||
            std::abs(elapsedCpu - elapsedSim) > kMisalign) {
          state.syncWallTick = nowTick;
          state.syncSimTime = state.simTime;
          ticks = 1;
        } else {
          const double behind = elapsedCpu - elapsedSim;
          ticks = std::clamp(
              static_cast<int>(std::lround(behind / fixedDt)), 1, 8);
        }
      }
      state.pendingSimDt = ticks * fixedDt;

      // Cap a catch-up burst by wall time too, so cheap ticks catch up but a run
      // of heavy ones yields instead of overrunning the frame (MuJoCo bounds the
      // burst by refreshTime the same way). Report the sim time actually run.
      const double budget = fixedDt * 2.0;
      auto *w = state.world.get();
      auto payload = [w, snap = std::move(snapshot), substeps, subDt, ticks,
                      budget]() {
        PhThread::setCurrentThreadPriority(PhThread::Priority::Low);
        w->syncFromScene(snap);
        const uint64_t t0 = SDL_GetPerformanceCounter();
        const double freq = static_cast<double>(SDL_GetPerformanceFrequency());
        int done = 0;
        for (int k = 0; k < ticks; ++k) {
          for (int i = 0; i < substeps; ++i)
            w->step(subDt);
          ++done;
          if (static_cast<double>(SDL_GetPerformanceCounter() - t0) / freq >
              budget)
            break;
        }
        StepResult result;
        result.simDt = done * (subDt * substeps);
        w->writeBack(result.writeBack);
        return result;
      };

      if (async) {
        state.future = std::async(std::launch::async, std::move(payload));
      } else {
        // A manual single step (non-running scene) must take effect now.
        StepResult result = payload();
        state.simTime += result.simDt;
        applyResult(result.writeBack);
      }
    }
  }
}

void PhSceneRuntime::stepOnce() {
  if (!_impl->scene)
    return;
  const float fps = _impl->scene->resolvedFps();
  const double fixedDt = fps > 0.0f ? 1.0 / fps : 1.0 / 60.0;
  runTaskSync([this, fixedDt](PhScene &) { tickSimulation(fixedDt, false); });
}

void PhSceneRuntime::applyControl(Control control) {
  switch (control) {
  case Control::Start:
    // Only a cold start defines the baseline; resuming from pause keeps it.
    if (_impl->scene->getSceneState() == PhScene::SceneState::Stopped)
      capturePlayBaseline();
    _impl->scene->start();
    break;
  case Control::Stop:
    if (_impl->scene->getSceneState() != PhScene::SceneState::Stopped)
      _impl->scene->stop();
    restorePlayBaseline();
    // Solver state was built from the played scene; the next start rebuilds it
    // from the restored one.
    _impl->physicsWorlds.clear();
    _impl->warnedPhysics.clear();
    _impl->bodyInterp.clear();
    break;
  case Control::Pause:
    _impl->scene->pause();
    break;
  case Control::Resume:
    _impl->scene->resume();
    break;
  }
}

void PhSceneRuntime::start() { postControl(Control::Start); }

void PhSceneRuntime::stop() { postControl(Control::Stop); }

void PhSceneRuntime::load() {
  runTaskSync([](PhScene &scene) { scene.load(); });
}

void PhSceneRuntime::unload() {
  runTaskSync([](PhScene &scene) { scene.unload(); });
}

void PhSceneRuntime::pause() { postControl(Control::Pause); }

void PhSceneRuntime::resume() { postControl(Control::Resume); }

void PhSceneRuntime::setThreaded(bool threaded) {
  const bool current = _impl->threaded.load(std::memory_order_acquire);
  if (current == threaded)
    return;

  if (threaded) {
    if (!_impl->scene)
      return;
    // Spin the loop thread now; it runs continuously (render + editor work)
    // regardless of scene play state until threading is turned off.
    _impl->threaded.store(true, std::memory_order_release);
    _impl->loopRunning.store(true, std::memory_order_release);
    _impl->thread = std::jthread(
        [this](std::stop_token stopToken) { this->loopThread(stopToken); });
  } else {
    if (_impl->thread.joinable()) {
      _impl->thread.request_stop();
      _impl->thread.join();
    }
    _impl->loopRunning.store(false, std::memory_order_release);
    _impl->threaded.store(false, std::memory_order_release);
  }
}

bool PhSceneRuntime::isThreaded() const {
  return _impl->threaded.load(std::memory_order_acquire);
}

float PhSceneRuntime::getCurrentFPS() const {
  return _impl->currentFPS.load(std::memory_order_acquire);
}

void PhSceneRuntime::loopThread(std::stop_token stopToken) {
  {
    std::lock_guard lock(_impl->threadIdentityMutex);
    _impl->runtimeThreadId = std::this_thread::get_id();
  }

  const uint64_t frequency = SDL_GetPerformanceFrequency();
  uint64_t lastTime = SDL_GetPerformanceCounter();
  // The loop does not start the scene: play state is driven by Control entries
  // (start/stop/pause/resume) so an opened scene renders while still Stopped.
  refreshLifecycleSnapshot();

  while (!stopToken.stop_requested()) {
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
    // The target rate is owned by the scene; reading it here (on the runtime
    // thread) is safe and picks up property edits applied in stepRuntime.
    const float target = _impl->scene->resolvedFps();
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

  // Loop teardown leaves the scene's play state intact (decoupled from the
  // thread); the owner stops/unloads the scene explicitly.
  refreshLifecycleSnapshot();

  {
    std::lock_guard lock(_impl->threadIdentityMutex);
    _impl->runtimeThreadId = {};
  }
}

void PhSceneRuntime::stepRuntime(double frameTime) {
  {
    std::lock_guard lock(_impl->taskMutex);
    _impl->pendingTasks.swap(_impl->processingTasks);
  }
  const bool tasksRan = !_impl->processingTasks.empty();
  for (auto &task : _impl->processingTasks)
    if (task)
      task(*_impl->scene);
  _impl->processingTasks.clear();

  bool eventsRan = false;
  _impl->eventQueue.drain([this, &eventsRan](const PhEventEnvelope &e) {
    eventsRan = true;
    _impl->scene->onSceneEvent(e);
  });

  const bool running =
      _impl->scene->getSceneState() == PhScene::SceneState::Running;

  // A static, idle scene need not re-render: only redraw when it is animating
  // (running), holds live streaming content (video/webcam), or something may
  // have changed it this step (tasks/events).
  const bool sceneMaybeDirty =
      running || tasksRan || eventsRan || _impl->scene->hasLiveContent();
  const uint64_t profFreq = SDL_GetPerformanceFrequency();
  const uint64_t profT0 = SDL_GetPerformanceCounter();
  if (!running) {
    _impl->tickAccumulator = 0.0;
    _impl->bodyInterp.clear(); // no stale blend targets while stopped/paused
    _impl->interpLastConsumeTick = 0;
  } else {
    // Drive the physics once per rendered frame. The solve runs off-thread with
    // real-time sync (see tickSimulation): it consumes the last finished step,
    // then launches the next sized to track wall time -- catching up when it can
    // and degrading to slow motion when it cannot -- so rendering never blocks on
    // it and the frame rate stays the render's own.
    const float fps = _impl->scene->resolvedFps();
    const double fixedDt = fps > 0.0f ? 1.0 / fps : 1.0 / 60.0;
    tickSimulation(fixedDt);

    // Render the dynamic bodies at the interpolated pose between their last two
    // physics results. The blend advances with wall time over the measured
    // solve interval (not the fixed timestep), so an async solve that spans
    // several frames animates smoothly instead of holding then jumping.
    if (auto *scene3d = dynamic_cast<PhScene3d *>(_impl->scene.get());
        scene3d && !_impl->bodyInterp.empty() &&
        _impl->interpLastConsumeTick != 0) {
      const uint64_t now = SDL_GetPerformanceCounter();
      const double since =
          static_cast<double>(now - _impl->interpLastConsumeTick) /
          static_cast<double>(SDL_GetPerformanceFrequency());
      const double alpha =
          std::clamp(since / std::max(_impl->interpIntervalSec, 1e-4), 0.0, 1.0);
      for (const auto &[nodeId, interp] : _impl->bodyInterp)
        if (interp.hasPrev)
          scene3d->setBodyWorldPose(
              nodeId, interp.prev.lerp(interp.curr,
                                       static_cast<float>(alpha)));
    }
  }

  const uint64_t profT1 = SDL_GetPerformanceCounter(); // physics + interp done

  std::vector<PhSceneRenderRequest> requests;
  {
    std::lock_guard lock(_impl->renderMutex);
    // Drop viewports retired since the last step. Erasing only here, on the
    // runtime thread, is what lets the render loop below hold a state pointer
    // across an unlocked render: no other thread can invalidate it.
    std::erase_if(_impl->renderStates,
                  [](const auto &entry) { return entry.second.removePending; });
    requests.reserve(_impl->renderStates.size());
    for (const auto &[_, state] : _impl->renderStates)
      if (state.request.enabled)
        requests.push_back(state.request);
  }

  // New render epoch: scene state is now fixed for this step, so each canvas
  // renders its master once and the requests below (viewport + outputs) share
  // it instead of re-rendering.
  if (auto *scene2d = dynamic_cast<PhScene2d *>(_impl->scene.get()))
    scene2d->beginRenderEpoch();

  for (const auto &request : requests) {
    // Canvas-output requests size from the canvas itself, so they ignore the
    // request's width/height (which a viewport request requires to be > 0).
    const bool canvasOutput = !request.canvasId.empty();
    if (request.viewportId == 0 ||
        (!canvasOutput && (request.width <= 0 || request.height <= 0)))
      continue;

    // Only `request` and the published frames are shared with other threads;
    // the renderers and the bookkeeping below belong to the runtime thread. So
    // the lock is taken to resolve the state and again to publish, never across
    // the render itself: holding it there stalls the Qt render thread in
    // latestFrame() for the whole GPU pass plus read-back.
    RuntimeViewportRenderState *statePtr = nullptr;
    {
      std::lock_guard lock(_impl->renderMutex);
      auto it = _impl->renderStates.find(request.viewportId);
      if (it == _impl->renderStates.end())
        continue;
      statePtr = &it->second;
    }
    auto &state = *statePtr;

    // Skip re-rendering a static scene whose output cannot have changed.
    if (state.hasRenderedFrame && !sceneMaybeDirty &&
        sameRenderOutput(state.lastRenderedRequest, request))
      continue;

    const uint64_t frameIndex = state.nextFrameIndex++;
    const PhImage *image = nullptr;
    PhImage canvasImage;
    std::shared_ptr<PhGpuTexture> canvasGpuTexture;
    int canvasGpuWidth = 0, canvasGpuHeight = 0;

    // Hold the shared GPU lock only around the GPU work; the CPU frame copy
    // below runs outside it so other runtimes are not blocked by the memcpy.
    {
      std::lock_guard gpuLock(gpuRenderMutex());
      if (auto *scene2d = dynamic_cast<PhScene2d *>(_impl->scene.get())) {
        scene2d->updateTextures();
        if (!request.canvasId.empty()) {
          // Raw canvas output. For a GPU sink, render the master texture and
          // share it directly (zero-copy); otherwise read it back to a CPU
          // frame.
          for (auto *node : scene2d->getCanvases()) {
            if (node->getId() != request.canvasId)
              continue;
            if (auto *canvas = node->getComponent<PhCanvasComponent2d>()) {
              if (request.gpuFrame)
                canvasGpuTexture =
                    canvas->renderToTexture(canvasGpuWidth, canvasGpuHeight);
              else if (canvas->renderToImage(canvasImage))
                image = &canvasImage;
            }
            break;
          }
        } else {
          state.renderer2d.setSize(request.width, request.height);
          state.renderer2d.setClearColor(scene2d->getClearColor());
          if (state.renderer2d.render(*scene2d))
            image = state.renderer2d.image();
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
          // A viewport renders every frame, so pipeline the readback: the render
          // thread stops stalling on the GPU (one frame of latency), which is the
          // biggest per-frame cost with the CPU read-back path.
          state.renderer3d.setPipelinedReadback(true);
          const bool ok = request.editorView
                              ? state.renderer3d.renderEditor(*scene3d, *camera,
                                                              selectedNodes)
                              : state.renderer3d.render(*scene3d);
          if (ok)
            image = state.renderer3d.image();
        }
      }
    }

    if (canvasGpuTexture) {
      auto frame = std::make_shared<PhSceneRenderGpuFrame>();
      frame->viewportId = request.viewportId;
      frame->frameIndex = frameIndex;
      frame->width = canvasGpuWidth;
      frame->height = canvasGpuHeight;
      frame->texture = std::move(canvasGpuTexture);
      {
        std::lock_guard lock(_impl->renderMutex);
        state.latestGpuFrame = std::move(frame);
      }
      state.lastRenderedRequest = request;
      state.hasRenderedFrame = true;
    } else if (image) {
      // Build the frame first: the copy out of the render target is the
      // expensive half, and no reader needs the lock held for it.
      auto frame = makeFrame(request, frameIndex, *image);
      {
        std::lock_guard lock(_impl->renderMutex);
        state.latestFrame = std::move(frame);
      }
      state.lastRenderedRequest = request;
      state.hasRenderedFrame = true;
    }
  }

  const uint64_t profT2 = SDL_GetPerformanceCounter(); // render done

  _impl->scene->flushPendingDeletions();

  // Republish the lifecycle snapshot and object directory only when the scene
  // may have changed this step. An idle, static scene would otherwise rebuild a
  // full reflected directory DTO every frame for no reason.
  if (sceneMaybeDirty) {
    refreshLifecycleSnapshot();
    publishObjectDirectory();
  }

  // Attribute the frame's cost across phases and log a rolling average, so a
  // heavy scene's real bottleneck (physics / render / directory publish) is
  // visible instead of guessed. Only while running.
  if (running) {
    const uint64_t profT3 = SDL_GetPerformanceCounter();
    const double toMs = 1000.0 / static_cast<double>(profFreq);
    _impl->profPhysicsMs += static_cast<double>(profT1 - profT0) * toMs;
    _impl->profRenderMs += static_cast<double>(profT2 - profT1) * toMs;
    _impl->profPublishMs += static_cast<double>(profT3 - profT2) * toMs;
    if (++_impl->profFrames >= 60) {
      const double n = _impl->profFrames;
      PH_LOG_INFO("[frame-prof] physics={:.1f}ms render={:.1f}ms "
                  "publish={:.1f}ms (avg over {} frames)",
                  _impl->profPhysicsMs / n, _impl->profRenderMs / n,
                  _impl->profPublishMs / n, _impl->profFrames);
      _impl->profPhysicsMs = _impl->profRenderMs = _impl->profPublishMs = 0.0;
      _impl->profFrames = 0;
    }
  }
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
  if (frameTime > 0.0)
    _impl->currentFPS.store(static_cast<float>(1.0 / frameTime),
                            std::memory_order_relaxed);

  stepRuntime(frameTime);
}

void PhSceneRuntime::flush() {
  // Drain queued work at a safe point without advancing simulation time or the
  // frame-rate measurement; threaded runtimes drain themselves on their loop.
  if (_impl->threaded.load(std::memory_order_acquire))
    return;
  if (!_impl->scene)
    return;
  stepRuntime(0.0);
}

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
  const bool loopRunning = _impl->loopRunning.load(std::memory_order_acquire);
  if (threaded && loopRunning) {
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
                                      PhCommandServer *commandServer,
                                      bool enforceLock) {
  if (!builder)
    return;
  postTask([this, sessionId, builder = std::move(builder), commandServer,
            enforceLock](PhScene &scene) mutable {
    auto edit = builder(scene);
    if (!edit)
      return;
    auto *resolvedTarget = edit->target.get();
    if (!resolvedTarget)
      return;

    // Edit lock: reject editor-driven property edits on locked objects. The
    // "locked" property itself is always allowed so unlock is never trapped.
    // Runtime/graph-driven edits (enforceLock=false) bypass the lock.
    if (enforceLock && edit->name != "locked") {
      if (auto *so = dynamic_cast<PhSceneObject *>(resolvedTarget);
          so && so->isLockedInHierarchy())
        return;
    }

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
  // A viewport re-requesting after it retired (e.g. a view that cleared its
  // scene and then set a new one) must not be erased by the pending retire.
  state.removePending = false;
  state.request = std::move(request);
}

void PhSceneRuntime::removeRenderRequest(uint64_t viewportId) {
  std::lock_guard lock(_impl->renderMutex);
  auto it = _impl->renderStates.find(viewportId);
  if (it == _impl->renderStates.end())
    return;
  // Retire it rather than erase it here: the runtime thread renders while
  // holding a pointer into this map without the lock, so only it may remove
  // entries. Disabling the request stops any further render immediately.
  it->second.request.enabled = false;
  it->second.removePending = true;
}

std::shared_ptr<const PhSceneRenderFrame>
PhSceneRuntime::latestFrame(uint64_t viewportId) const {
  std::lock_guard lock(_impl->renderMutex);
  auto it = _impl->renderStates.find(viewportId);
  return it != _impl->renderStates.end() ? it->second.latestFrame : nullptr;
}

std::shared_ptr<const PhSceneRenderGpuFrame>
PhSceneRuntime::latestGpuFrame(uint64_t viewportId) const {
  std::lock_guard lock(_impl->renderMutex);
  auto it = _impl->renderStates.find(viewportId);
  return it != _impl->renderStates.end() ? it->second.latestGpuFrame : nullptr;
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
