#include "scene/PhSceneRuntime.hpp"

#include "PhEngine.hpp"
#include "animation/PhTimelinePlayer.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/device/PhAudioStem.hpp"
#include "command/PhCommandServer.hpp"
#include "command/property/PhPropertyEditSession.hpp"
#include "core/PhHostClock.hpp"
#include "core/PhImage.hpp"
#include "core/PhLog.hpp"
#include "core/PhProviderServer.hpp"
#include "core/PhShowClock.hpp"
#include "core/PhStepProfile.hpp"
#include "core/PhTransportProvider.hpp"
#include "event/PhEventQueue.hpp"
#include "event/PhEventServer.hpp"
#include "expression/PhExpressionRunner.hpp"
#include "font/PhFontSystem.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuFence.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuSharedSwapchain.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "os/PhEnvironment.hpp"
#include "os/PhThread.hpp"
#include "output/PhDisplayClock.hpp"
#include "physics/PhPhysicsProvider.hpp"
#include "physics/PhPhysicsWorld.hpp"
#include "render/PhPictureSample.hpp"
#include "render/PhPicturesShown.hpp"
#include "resource/PhResource.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/PhScene2d.hpp"
#include "scene/2d/PhScene2dRenderer.hpp"
#include "scene/2d/components/PhCameraComponent2d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPhysicsReader3d.hpp"
#include "scene/3d/PhPhysicsWriter3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dArchive.hpp"
#include "scene/3d/PhScene3dRenderer.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhPanoramicCameraComponent3d.hpp"
#include "scene/3d/components/PhProjectorComponent3d.hpp"
#include "scene/3d/components/PhUvCameraComponent3d.hpp"
#include "scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp"
#include "scene/PhAnimationPreview.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhMovingDetail.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneHold.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "scene/PhScenePlayer.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/PhShowPlaying.hpp"
#include "scene/PhTreeRoster.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/PhSceneCompositeRenderer.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/prefab/PhPrefabUse.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

std::timed_mutex &PhSceneRuntime::gpuRenderMutex() {
  // The GPU submission lock lives on PhGpuServer now; kept here as an alias so
  // scene-side callers need not reach into the GPU layer.
  return PhGpuServer::renderMutex();
}

namespace {

// A command executed while a runtime runs its scene has its undo and redo run
// there too (PhCommandDispatchScope): they arrive on the editor's thread while
// the loop thread walks the same scene. The commands outlive the runtime, so it
// is let go of under the lock when it goes, and a command of a closed scene is
// then left alone.
struct CommandHost {
  std::mutex mutex;
  PhSceneRuntime *runtime = nullptr;
};

// The host whose scene this thread is running right now. Work for it runs in
// place: it is already where it has to be, and whoever holds the host's lock
// may be waiting for this very thread.
thread_local const CommandHost *tRunningCommandHost = nullptr;

// PhSceneRuntime::stepping().
thread_local PhSceneRuntime *tStepping = nullptr;

struct Stepping {
  explicit Stepping(PhSceneRuntime *runtime)
      : _previous(std::exchange(tStepping, runtime)) {}
  ~Stepping() { tStepping = _previous; }
  Stepping(const Stepping &) = delete;
  Stepping &operator=(const Stepping &) = delete;

private:
  PhSceneRuntime *_previous;
};

class RunningCommandHost {
public:
  RunningCommandHost(const std::shared_ptr<CommandHost> &host,
                     std::shared_ptr<const PhCommandDispatch> dispatch)
      : _previous(std::exchange(tRunningCommandHost, host.get())),
        _scope(std::move(dispatch)) {}
  ~RunningCommandHost() { tRunningCommandHost = _previous; }
  RunningCommandHost(const RunningCommandHost &) = delete;
  RunningCommandHost &operator=(const RunningCommandHost &) = delete;

private:
  const CommandHost *_previous;
  PhCommandDispatchScope _scope;
};

struct RuntimeViewportRenderState {
  PhSceneRenderRequest request;
  PhSceneCompositeRenderer rendererComposite;
  PhScene2dRenderer renderer2d;
  PhScene3dRenderer renderer3d;
  std::shared_ptr<const PhSceneRenderFrame> latestFrame;
  std::shared_ptr<const PhSceneRenderGpuFrame> latestGpuFrame;
  uint64_t nextFrameIndex = 1;
  uint64_t lastRenderAttemptTick = 0;
  PhSceneRenderRequest lastRenderedRequest;
  bool hasRenderedFrame = false;
  // A preview render that was held back by the output-preview rate limit and
  // is still owed: the scene changed, but this view has not shown it yet.
  bool previewOwed = false;
  // What drawing this view costs a step -- picking up its read-back, the
  // render, the copy out -- as a peak that decays: whether the next one fits
  // in what is left of the frame (see viewFits in stepRuntime).
  int64_t costNs = 0;
  // Frames to publish this view's pictures in (makeFrame).
  std::vector<std::shared_ptr<PhSceneRenderFrame>> framePool;
  // The request the last render was made for. With a pipelined read-back its
  // image arrives a step later, and is published as having been made for this.
  PhSceneRenderRequest renderingRequest;
  // Set by removeRenderRequest from any thread; the runtime thread does the
  // actual erase at the top of its render section.
  bool removePending = false;

  // The request's shared textures as the engine's device has them, and the
  // picture that may be on its way into one of them (PhGpuSharedSwapchain).
  // Not open when the device could not open them: the view is read back then.
  PhGpuSharedSwapchainWriter sharedWriter;
  // What a request's eye is drawn through: a camera the scene never sees, moved
  // to where the eye is for each picture (as a capture does).
  std::unique_ptr<PhNode3d> eyeRig;

  // How much of it is drawn while it is being moved (detailOf).
  PhMovingDetail detail;
  // What the last picture was made through, and PhScene3d::moves() of it.
  PhMatrix4f drawnThrough = PhMatrix4f::Zero();
  uint64_t drawnMoves = 0;
  // The GPU was still busy with the last picture when a new one was due.
  bool isBehind = false;
};

// Of the picture about to be drawn of the editor's own view. `hasOverrun`: the
// step before this one took longer than it has.
PhMovingDetail::Detail detailOf(RuntimeViewportRenderState &state,
                                const PhScene3d &scene,
                                const PhCameraComponent3d &camera,
                                PhViewQuality quality, bool hasOverrun,
                                int64_t periodNs) {
  const PhMatrix4f through = camera.viewProjectionMatrix();
  const uint64_t moves = scene.moves();
  const bool isMoved = state.drawnMoves != moves ||
                       state.drawnThrough.toEigen() != through.toEigen();
  state.drawnThrough = through;
  state.drawnMoves = moves;
  return state.detail.next(quality, isMoved, state.isBehind || hasOverrun,
                           PhHostClock::now(), periodNs);
}

// Whether two requests would produce the same image, so an unchanged static
// scene can reuse its last frame instead of re-rendering + reading back.
bool sameRenderOutput(const PhSceneRenderRequest &a,
                      const PhSceneRenderRequest &b) {
  return a.width == b.width && a.height == b.height &&
         a.pixelRatio == b.pixelRatio && a.clearColor == b.clearColor &&
         a.cameraId == b.cameraId && a.editorView == b.editorView &&
         a.shadingMode == b.shadingMode && a.quality == b.quality &&
         a.selectedObjectIds == b.selectedObjectIds &&
         a.canvasId == b.canvasId && a.sharedTargets == b.sharedTargets &&
         a.eye.enabled == b.eye.enabled && a.eye.tag == b.eye.tag;
}

// Whether the last picture made for `a` is still a picture of what `b` asks
// for -- the same size, from the same viewpoint -- merely an older one. When
// it is, showing it one step longer while the new one is read back is
// harmless; when it is not (a resize would stretch it), the new picture has to
// be there at once. A selection or a clear colour changes what is drawn, not
// what it is a picture of.
bool sameRenderShape(const PhSceneRenderRequest &a,
                     const PhSceneRenderRequest &b) {
  // Other shared textures count as another picture: the view shows nothing
  // from them until one has been drawn there.
  return a.width == b.width && a.height == b.height &&
         a.pixelRatio == b.pixelRatio && a.cameraId == b.cameraId &&
         a.editorView == b.editorView && a.canvasId == b.canvasId &&
         a.sharedTargets == b.sharedTargets;
}

// Where a view's picture goes this step.
enum class SharedTarget {
  None, // read back: the request has no shared textures, or none usable
  Busy, // every shared texture is spoken for: draw nothing this step
  Ready,
};

// Brings the textures `state` has open in line with the ones `request` names,
// and takes one to draw into. Holds the GPU lock: textures are opened and
// released here.
SharedTarget acquireSharedTarget(RuntimeViewportRenderState &state,
                                 const PhSceneRenderRequest &request,
                                 PhGpuDevice &device, PhGpuTexture *&target) {
  target = nullptr;
  if (!state.sharedWriter.bind(request.sharedTargets, device))
    return SharedTarget::None;
  const auto &desc = state.sharedWriter.swapchain()->desc();
  if (static_cast<int>(desc.width) != request.width ||
      static_cast<int>(desc.height) != request.height)
    return SharedTarget::None;

  target = state.sharedWriter.begin();
  return target ? SharedTarget::Ready : SharedTarget::Busy;
}
// The frames a view has published, kept to be written again once nobody else
// holds them.
//
// ⚠️ Not a new one each time. A view's frame is the whole picture -- 33MB at
// 4K -- and a fresh buffer that size is fresh pages: the copy into it faulted
// every one of them in, and was zero-filled first. That made the copy take
// anything from 2 to 10ms, on the runtime thread of a scene a projector was
// waiting for.
using FramePool = std::vector<std::shared_ptr<PhSceneRenderFrame>>;

std::shared_ptr<const PhSceneRenderFrame>
makeFrame(const PhSceneRenderRequest &request, uint64_t frameIndex,
          const PhImage &image, FramePool &pool) {
  if (!image.isValid())
    return nullptr;
  std::shared_ptr<PhSceneRenderFrame> frame;
  for (auto &spare : pool)
    if (spare.use_count() == 1) {
      frame = spare;
      break;
    }
  if (!frame) {
    frame = std::make_shared<PhSceneRenderFrame>();
    // Three: the one shown, the one the editor is picking up, this one.
    if (pool.size() < 3)
      pool.push_back(frame);
  }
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

// The camera a request's eye is drawn through, at the eye for this picture.
// Null when the node it is on has gone.
PhCameraComponent3d *eyeCamera(RuntimeViewportRenderState &state,
                               PhScene3d &scene,
                               const PhSceneRenderRequest &request) {
  PhMatrix4f world = request.eye.anchorFromEye;
  if (!request.cameraId.empty()) {
    auto *anchor = findSceneObjectById<PhNode3d>(scene, request.cameraId);
    if (!anchor)
      return nullptr;
    world = PhMatrix4f(anchor->worldMatrix() * request.eye.anchorFromEye);
  }
  if (!state.eyeRig) {
    state.eyeRig = std::make_unique<PhNode3d>("RuntimeEye");
    state.eyeRig->addComponent(std::make_shared<PhCameraComponent3d>());
  }
  PhTransformf eye(world);
  eye.setScale(PhVector3f::Ones());
  state.eyeRig->transform() = eye;
  auto *camera = state.eyeRig->getComponent<PhCameraComponent3d>();
  camera->setIntrinsics(request.eye.lens);
  camera->setNearPlane(request.eye.nearPlane);
  camera->setFarPlane(request.eye.farPlane);
  return camera;
}

// Result of one off-thread simulation tick.
struct StepResult {
  PhPhysicsWriteBack writeBack;
  double simDt = 0.0;
  double solveMs = 0.0;
};

// Wait until the performance counter reaches `deadline`, to within a few
// microseconds. Sleeps while the deadline is far, then spins for the last
// stretch.
//
// Not SDL_DelayPrecise: handed the ~2ms left after the coarse wait, it leaves
// the final sub-millisecond to the OS timer, and on Windows even the
// high-resolution waitable timer overshoots that by up to ~0.5ms. Measured on
// D3D12, that turned a 16.667ms frame into 16.96ms -- the scene ran at 59fps,
// and against a 60Hz output every second showed one frame twice.
//
// ⚠️ And the last stretch keeps the processor: it tells the processor it is
// spinning, not the scheduler that someone else may go first. Yielding there
// (std::this_thread::yield) is an offer the scheduler is free to take for as
// long as it likes, and macOS takes it by dropping the thread to the lowest
// priority until it next runs. With nothing else wanting the core that is at
// once; with anything else wanting it -- another scene's thread waking for
// the same refresh is enough -- it was up to a scheduler quantum later, and a
// step meant for one refresh began 5 to 9ms into it. Measured on an M4 with
// every core busy, a wait ending by yielding was late by 4.6ms at the median
// and 16ms at worst; ending by spinning, on time at the median.
void waitUntilCounter(uint64_t deadline, uint64_t frequency) {
  // Longer than the timer's worst overshoot, so the sleep never passes the
  // deadline; the spin covers the rest.
  const uint64_t spinTicks = frequency * 3 / 2000; // 1.5ms
  for (;;) {
    const uint64_t current = SDL_GetPerformanceCounter();
    if (current >= deadline)
      return;
    const uint64_t remaining = deadline - current;
    if (remaining > spinTicks)
      SDL_DelayNS((remaining - spinTicks) * 1'000'000'000ull / frequency);
    else
      SDL_CPUPauseInstruction();
  }
}
} // namespace

struct PhSceneRuntime::QueuedTask {
  Task task;
  TaskCompletion completion = {};
  Look look = {}; // in place of the task

  // Whether it may have changed the scene.
  bool run(PhScene &scene) {
    if (look)
      return look(scene);
    if (task)
      task(scene);
    return true;
  }
};

struct PhSceneRuntime::Impl {
  using QueuedTask = PhSceneRuntime::QueuedTask;

  // The threaded loop is kept running by `threaded`/`loopRunning`, independent
  // of scene play state, so an opened-but-stopped scene still renders and
  // processes editor work.
  std::shared_ptr<PhScene> scene;
  PhShowPlaying show; // with the other machines of it
  PhSceneHold hold;
  // Shared, for a timeline that plays the scene may outlive it.
  std::shared_ptr<PhScenePlayer> player = std::make_shared<PhScenePlayer>();
  PhEventQueue eventQueue;
  std::mutex taskMutex;
  std::vector<QueuedTask> pendingTasks;
  std::vector<QueuedTask> processingTasks;
  // Callers blocked in runTaskSync (guarded by taskMutex). While there are
  // any, the loop does not sleep out the frame: it runs the queue as it fills
  // -- in order, their tasks and whatever was queued ahead of them. At 60fps a
  // script making a hundred calls would otherwise take a hundred frames.
  size_t syncWaiters = 0;
  std::condition_variable taskArrived;
  // Set when tasks ran between steps, so the next step still redraws and
  // republishes what they changed.
  std::atomic<bool> ranSinceStep{false};
  // PhResource::rebuildCount and PhFontSystem::revision, at the last step.
  uint64_t rebuildsSeen = 0;
  PhPicturesShown picturesShown;
  std::atomic<bool> stepsOnRequest{false};
  std::atomic<uint64_t> stepRequests{0};
  std::unordered_map<uint64_t, PhPropertyEditSession> propertyEditSessions;

  std::jthread thread;
  mutable std::mutex threadIdentityMutex;
  std::thread::id runtimeThreadId;
  std::atomic<bool> threaded{false};
  std::atomic<bool> loopRunning{false};

  // What commands executed while this runtime runs its scene are undone and
  // redone through (see RunningCommandHost).
  std::shared_ptr<CommandHost> commandHost = std::make_shared<CommandHost>();
  std::shared_ptr<const PhCommandDispatch> commandDispatch;

  std::atomic<float> currentFPS{0.0f};
  // The frames counted toward the next currentFPS reading, and the tick the
  // count began at (0 = not started). Stepping thread only.
  uint64_t fpsWindowStart = 0;
  uint32_t fpsWindowFrames = 0;

  // What the steps of that half second took. Stepping thread only, but for
  // the reading.
  int64_t stepWaitedNs = 0; // of the step under way: see StepTimes::stepMs
  int64_t lastStepNs = 0;
  int64_t windowStepNs = 0;
  int64_t windowLongestNs = 0;
  uint32_t windowSteps = 0;
  // Of the physics: the longest solve of the tick under way, what the ticks
  // that are over took, and what the scene went on by and did not.
  double tickSolveMs = 0.0;
  double windowSolveMs = 0.0;
  uint32_t windowSolves = 0;
  double windowGone = 0.0;
  double windowHeld = 0.0;
  mutable std::mutex stepTimesMutex;
  StepTimes stepTimes;
  PhStepProfile profile;
  // Since the last step, by stepOnce(). The stepping thread's alone.
  bool steppedByHand = false;

  void countStep(int64_t beganNs) {
    const int64_t tookNs =
        std::max<int64_t>(0, PhHostClock::now() - beganNs - stepWaitedNs);
    lastStepNs = tookNs;
    windowStepNs += tookNs;
    windowLongestNs = std::max(windowLongestNs, tookNs);
    ++windowSteps;
  }

  void countSolve() {
    if (tickSolveMs <= 0.0)
      return;
    PhStepProfile::solved(tickSolveMs);
    windowSolveMs += std::exchange(tickSolveMs, 0.0);
    ++windowSolves;
  }

  void publishStepTimes(float fps, bool ownPace) {
    if (windowSteps == 0)
      return;
    constexpr double kMs = 1e-6;
    StepTimes next;
    next.stepMs = static_cast<float>(static_cast<double>(windowStepNs) * kMs /
                                     windowSteps);
    next.longestStepMs =
        static_cast<float>(static_cast<double>(windowLongestNs) * kMs);
    const float target = scene ? scene->resolvedFps() : 0.0f;
    if (windowHeld > 0.0)
      next.speed = static_cast<float>(windowGone / (windowGone + windowHeld));
    next.isLate = next.speed < 0.9f ||
                  (target > 0.0f && (next.stepMs > 1000.0f / target ||
                                     (ownPace && fps < target * 0.9f)));
    if (windowSolves > 0)
      next.solveMs = static_cast<float>(windowSolveMs / windowSolves);
    // One under way all this while: as long as the last, for all we know.
    const bool isSolving = windowSolves == 0 && windowHeld > 0.0;
    windowStepNs = 0;
    windowLongestNs = 0;
    windowSteps = 0;
    windowSolveMs = 0.0;
    windowSolves = 0;
    windowGone = 0.0;
    windowHeld = 0.0;
    std::lock_guard lock(stepTimesMutex);
    if (isSolving)
      next.solveMs = stepTimes.solveMs;
    stepTimes = next;
  }

  // Count a frame that began at `tick`, publishing the rate over each half
  // second. An average, not 1 / the last frame: frames are scheduled on an
  // absolute clock, so one that wakes half a millisecond late is followed by
  // one that much shorter -- the rate holds, but a per-frame reading swung
  // between 58 and 62 on it and read as a scene that could not hold 60.
  //
  // Not `ownPace`: something outside the scene said when.
  void countFrame(uint64_t tick, bool ownPace = true) {
    if (fpsWindowStart == 0) {
      fpsWindowStart = tick;
      return;
    }
    ++fpsWindowFrames;
    const uint64_t frequency = SDL_GetPerformanceFrequency();
    const uint64_t elapsed = tick - fpsWindowStart;
    if (elapsed < frequency / 2)
      return;
    const auto fps = static_cast<float>(static_cast<double>(fpsWindowFrames) *
                                        static_cast<double>(frequency) /
                                        static_cast<double>(elapsed));
    currentFPS.store(fps, std::memory_order_relaxed);
    publishStepTimes(fps, ownPace);
    fpsWindowStart = tick;
    fpsWindowFrames = 0;
  }
  // Numerator in the high half, denominator in the low: both halves change
  // together, so a reader never sees one rate's numerator with another's
  // denominator.
  std::atomic<uint64_t> targetRatio{(uint64_t{60} << 32) | 1};

  // Caller is the runtime thread, which is the only one allowed to ask the
  // scene.
  void publishTargetRatio() {
    if (!scene)
      return;
    const PhFrameRatio ratio = scene->resolvedFrameRatio();
    targetRatio.store((static_cast<uint64_t>(ratio.numerator) << 32) |
                          static_cast<uint32_t>(ratio.denominator),
                      std::memory_order_relaxed);
  }

  mutable std::mutex renderMutex;
  std::unordered_map<uint64_t, RuntimeViewportRenderState> renderStates;
  mutable std::mutex lifecycleMutex;
  PhSceneLifecycleSnapshot lifecycleSnapshot;
  mutable std::mutex objectDirectoryMutex;
  std::shared_ptr<const PhSceneObjectDirectory> latestObjectDirectory;
  // Touched as the directory is published only.
  PhSceneObjectDescriber objectDescriber;
  // What of the scene has something that plays.
  PhTreeRoster transports;
  // One live solver per PhPhysicsWorldComponent3d, keyed by its object id.
  struct PhysicsWorldState {
    // What the world is told, and who puts back what it says.
    PhPhysicsReader3d reader;
    PhPhysicsWriter3d writer;
    std::unique_ptr<PhPhysicsWorld> world;
    std::string backendName;
    // In-flight physics step (sync+step+writeBack, which touch only the world).
    // Kept off the runtime thread so a heavy solve doesn't block rendering; at
    // most one is outstanding, and it is always awaited before the world dies.
    std::future<StepResult> future;
    // The last result, put back by now: the next one is made in its place, and
    // off the runtime thread it is let go of.
    PhPhysicsWriteBack spent;
    double simTime = 0.0;
  };
  std::unordered_map<std::string, PhysicsWorldState> physicsWorlds;
  std::unordered_set<std::string> warnedPhysics;
  // Scene state as of the last Stopped -> Running transition. Play is a
  // non-destructive overlay: stopping rewinds the scene to this. The ref table
  // holds the resources the baseline points at, so restore reconnects the very
  // same instances even when they were never published to a server.
  std::optional<PhArchive> playBaseline;
  PhArchiveRefTable playBaselineRefs;
  // Object ids and properties the rewind leaves as they are.
  std::set<std::pair<std::string, std::string>> keptThroughStop;

  // What the scene's file holds, as the scene writes it (markSaved). Runtime
  // thread.
  std::optional<PhArchive> savedForm;
  std::atomic<bool> modified{false};
  // Steps since the last comparison may have changed the scene: the first and
  // the last that did, and when that comparison was made. Runtime thread.
  bool modifiedCheckOwed = false;
  uint64_t firstChangeTick = 0;
  uint64_t lastChangeTick = 0;
  uint64_t lastModifiedCheckTick = 0;
  uint64_t modifiedCheckTicks = 0; // how long it took
  std::mutex modifiedCallbackMutex;
  std::function<void(bool)> modifiedCallback;
  std::function<bool()> modifiedIsWanted;
  std::function<void(PhScene::SceneState)> stateCallback;

  void setModified(bool now) {
    if (modified.exchange(now) == now)
      return;
    std::function<void(bool)> callback;
    {
      std::lock_guard lock(modifiedCallbackMutex);
      callback = modifiedCallback;
    }
    if (callback)
      callback(now);
  }

  uint64_t tickLastTime = 0;
  // The driven show's time at the last step (PhShowClock).
  std::optional<int64_t> drivenLastNs;
  double tickAccumulator = 0.0;

  // Rolling per-phase timing for the running loop, logged periodically so a
  // slow frame's cost can be attributed (physics vs render vs directory
  // publish). Last object-directory publish, to throttle it to ~15 Hz while
  // running.
  uint64_t lastDirectoryPublishTick = 0;

  // Whether the canvases feeding render textures have been drawn at least
  // once. Until then a static scene still owes them their first frame.
  bool canvasTargetsDrawn = false;

  // Per scene this one draws with: the last of its steps this one went on
  // from, and whether waiting for the next one ran out of time.
  struct SourceStep {
    uint64_t step = 0;
    bool timedOut = false;
  };
  std::unordered_map<std::string, SourceStep> sourceSteps;
  // When the step before this one began, for a scene stepped by its source
  // (followSource): what its wait for the source is counted from.
  std::chrono::steady_clock::time_point followedAt{};
  // When the last step was due to begin (PhHostClock) -- the
  // refresh it was given when a display paced it, when it began otherwise:
  // what the display's next one is counted from (PhDisplayClock::nextStep).
  int64_t displayStepNs = 0;
  // Likewise for a scene's offscreen cameras.
  bool offscreenCamerasDrawn = false;

  // Where each of the last steps' GPU work ends, oldest first: what a step
  // waits on before it submits more (see stepRuntime).
  std::deque<std::unique_ptr<PhGpuFence>> stepFences;
};

PhSceneRuntime::PhSceneRuntime(std::shared_ptr<PhScene> scene,
                               Directory directory)
    : _impl(std::make_unique<Impl>()) {
  _impl->scene = std::move(scene);
  if (_impl->scene)
    if (auto *es = PhEngine::instance().findSubsystem<PhEventServer>())
      es->registerQueue(_impl->scene.get(), &_impl->eventQueue);
  _impl->commandHost->runtime = this;
  _impl->commandDispatch = std::make_shared<const PhCommandDispatch>(
      [host = _impl->commandHost](const std::function<void()> &work) {
        if (tRunningCommandHost == host.get()) {
          work();
          return;
        }
        std::lock_guard lock(host->mutex);
        if (host->runtime)
          host->runtime->runTaskSync([&work](PhScene &) { work(); });
      });
  refreshLifecycleSnapshot();
  if (directory == Directory::Now)
    publishObjectDirectory();
  else
    _impl->latestObjectDirectory = std::make_shared<PhSceneObjectDirectory>();
}

PhSceneRuntime::~PhSceneRuntime() {
  {
    // After an undo in flight has run: its loop is still there to run it.
    std::lock_guard lock(_impl->commandHost->mutex);
    _impl->commandHost->runtime = nullptr;
  }
  setThreaded(false); // join the loop thread if running
  // Nothing runs its commands any more: they go now, with the scene, while
  // what they hold onto (the GPU, a script's interpreter) is still there.
  forgetHistory();
  if (_impl->scene &&
      _impl->scene->sceneState() != PhScene::SceneState::Stopped)
    _impl->scene->stop();
  if (_impl->scene)
    if (auto *es = PhEngine::instance().findSubsystem<PhEventServer>())
      es->unregisterQueue(_impl->scene.get(), &_impl->eventQueue);
  // Its cameras can no longer be drawn, so they are no longer offered, and
  // nothing waits for it any more.
  if (_impl->scene) {
    PhCameraFeed::forgetScene(_impl->scene->id());
    PhPointerRoutes::forgetScene(_impl->scene->id());
    PhSceneBoard::forgetScene(_impl->scene->id());
  }
}

void PhSceneRuntime::forgetHistory() {
  if (auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>())
    commands->forget(*_impl->commandDispatch);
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

// Play-session baseline: the scene says whether it has one (PhScene).
void PhSceneRuntime::capturePlayBaseline() {
  _impl->playBaselineRefs.clear();
  _impl->playBaseline =
      _impl->scene ? _impl->scene->savePlayBaseline(_impl->playBaselineRefs)
                   : std::nullopt;
}

void PhSceneRuntime::keepThroughStop(const std::string &objectId,
                                     const std::string &property) {
  _impl->keptThroughStop.emplace(objectId, property);
}

void PhSceneRuntime::restorePlayBaseline() {
  const auto kept = std::exchange(_impl->keptThroughStop, {});
  if (!_impl->playBaseline)
    return;
  std::vector<PhVariant> values;
  for (const auto &[id, property] : kept)
    values.push_back(PhPropertyEditSession::read(
        _impl->scene->findObjectById(id), property));
  _impl->scene->restorePlayBaseline(*_impl->playBaseline,
                                    _impl->playBaselineRefs);
  for (size_t i = 0; const auto &[id, property] : kept)
    if (const PhVariant &value = values[i++]; value.isValid())
      PhPropertyEditSession::applyDirect(_impl->scene->findObjectById(id),
                                         property, value);
  _impl->playBaseline.reset();
  _impl->playBaselineRefs.clear();
}

// Strip what this backend cannot simulate, saying so once per world and
// feature. Handing a provider constraints it does not implement is worse than
// dropping them: the scene loads and then quietly behaves as if the model had
// no joints at all. True when anything was.
bool PhSceneRuntime::dropUnsupported(PhPhysicsSceneSnapshot &snapshot,
                                     const PhPhysicsCapabilities &capabilities,
                                     const std::string &worldId,
                                     const std::string &worldName,
                                     const std::string &backendName) {
  bool isAny = false;
  auto drop = [&](PhPhysicsFeature feature, auto &items) {
    if (items.empty() || capabilities.supports(feature))
      return;
    isAny = true;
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
  drop(PhPhysicsFeature::Deformables, snapshot.deformables);
  drop(PhPhysicsFeature::TactileSensors, snapshot.tactileSensors);

  const auto warnBodyOption = [&](PhPhysicsFeature feature, auto requested,
                                  auto clear) {
    if (capabilities.supports(feature))
      return;
    size_t count = 0;
    for (auto &body : snapshot.bodies)
      if (requested(body)) {
        clear(body);
        ++count;
      }
    if (count == 0)
      return;
    isAny = true;
    const std::string key = worldId + "/" + phPhysicsFeatureName(feature);
    if (_impl->warnedPhysics.insert(key).second)
      PH_LOG_WARN(
          "PhSceneRuntime: backend '{}' does not support {}; {} bodies in "
          "physics world '{}' had that option ignored",
          backendName, phPhysicsFeatureName(feature), count, worldName);
  };
  warnBodyOption(
      PhPhysicsFeature::AxisLocks,
      [](const auto &body) { return body.lockFlags != 0; },
      [](auto &body) { body.lockFlags = 0; });
  warnBodyOption(
      PhPhysicsFeature::ContinuousCollision,
      [](const auto &body) { return body.continuousCollision; },
      [](auto &body) { body.continuousCollision = false; });

  warnBodyOption(
      PhPhysicsFeature::Forces,
      [](const auto &body) { return body.pull.isAny(); },
      [](auto &body) { body.pull = {}; });
  if (!capabilities.supports(PhPhysicsFeature::Forces))
    for (auto &deformable : snapshot.deformables)
      deformable.pulls.clear();

  if (!capabilities.supports(PhPhysicsFeature::SurfaceVelocity)) {
    size_t count = 0;
    for (auto &collider : snapshot.colliders) {
      if (collider.surfaceLinearVelocity.squaredNorm() == 0.0f &&
          collider.surfaceAngularVelocity.squaredNorm() == 0.0f)
        continue;
      collider.surfaceLinearVelocity.setZero();
      collider.surfaceAngularVelocity.setZero();
      ++count;
    }
    isAny |= count > 0;
    const std::string key =
        worldId + "/" + phPhysicsFeatureName(PhPhysicsFeature::SurfaceVelocity);
    if (count > 0 && _impl->warnedPhysics.insert(key).second)
      PH_LOG_WARN(
          "PhSceneRuntime: backend '{}' does not support {}; {} colliders in "
          "physics world '{}' had that option ignored",
          backendName, phPhysicsFeatureName(PhPhysicsFeature::SurfaceVelocity),
          count, worldName);
  }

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
  return isAny;
}

// One simulation tick: scene update followed by the physics world it drives.
// Both the running loop and a single manual step go through here, so stepping a
// paused scene advances physics exactly as playing it would.
void PhSceneRuntime::tickSimulation(double fixedDt, bool async) {
  auto *scene3d = dynamic_cast<PhScene3d *>(_impl->scene.get());
  if (!scene3d) {
    _impl->scene->step(fixedDt);
    return;
  }

  PhStepProfile::Part part(PhStepPart::Physics);
  const auto worlds = scene3d->physicsWorlds();
  if (worlds.empty()) {
    _impl->scene->step(fixedDt);
    _impl->physicsWorlds.clear();
    _impl->warnedPhysics.clear();
    return;
  }

  // No providers at all (no engine): the scene steps without physics.
  if (!PhEngine::instance().findSubsystem<PhProviderServer>()) {
    _impl->scene->step(fixedDt);
    return;
  }

  // Drop solvers whose world component is gone. (Each state's std::async future
  // blocks in its destructor, and is declared after its world, so an in-flight
  // solve finishes before the world it uses is torn down -- here and on stop.)
  std::unordered_set<std::string> live;
  for (const auto *world : worlds)
    live.insert(world->id());
  std::erase_if(_impl->physicsWorlds, [&live](const auto &entry) {
    return !live.contains(entry.first);
  });

  // Apply a solved step to the scene (runtime thread) and to the interpolation
  // targets: the pose just applied is "current", the prior "current" is "prev".
  auto applyResult = [&](Impl::PhysicsWorldState &state,
                         PhPhysicsWriteBack writeBack) {
    const double resultSimTime = state.simTime;
    state.writer.apply(*scene3d, writeBack);
    // Debug aid: PH_DEBUG_BODYPOS=<name substring> (* = every body) logs
    // that body's physics-world position/velocity each sim-second (plus every
    // step for the first 1.5s, to catch a startup transient). Reach for this
    // when something looks wrong only in the running editor: it tells a real
    // physics drift/kick apart from a display-only artifact (the interpolation
    // or a stale scene snapshot), which a headless repro of the same scene can
    // otherwise fail to show.
    if (const auto want = PhEnvironment::get("PH_DEBUG_BODYPOS")) {
      static double lastLog = -1e9;
      // Log every step for the first 1.5 s (to catch a startup transient), then
      // throttle to ~1 Hz.
      if (resultSimTime < 1.5 || resultSimTime - lastLog >= 1.0) {
        lastLog = resultSimTime;
        for (const auto &body : writeBack.bodies) {
          auto *node =
              dynamic_cast<PhNode3d *>(scene3d->findObjectById(body.nodeId));
          const std::string name = node ? node->name() : body.nodeId;
          if (*want == "*" || name.find(*want) != std::string::npos) {
            const auto &p = body.worldTransform.position();
            const auto &v = body.linearVelocity;
            PH_LOG_INFO("[BODYPOS] t={:.2f} {} pos=({:.4f}, {:.4f}, {:.4f}) "
                        "vel=({:.3f}, {:.3f}, {:.3f})",
                        resultSimTime, name, p.x(), p.y(), p.z(), v.x(), v.y(),
                        v.z());
          }
        }
      }
    }
    const uint64_t now = SDL_GetPerformanceCounter();
    const double frequency = static_cast<double>(SDL_GetPerformanceFrequency());
    state.writer.take(writeBack, state.simTime, now, frequency);
    state.spent = std::move(writeBack);
  };

  // Scene and all physics worlds share one simulation clock. Finish the
  // previous tick everywhere before advancing scene state and launching the
  // next one. Under load this deliberately becomes smooth slow motion; letting
  // scene->step run while a solver is pending applies an old physics pose to a
  // newer scene time and looks like temporal rollback.
  bool pending = false;
  for (auto &[_, state] : _impl->physicsWorlds) {
    if (!state.future.valid())
      continue;
    if (async && state.future.wait_for(std::chrono::seconds(0)) !=
                     std::future_status::ready) {
      pending = true;
      continue;
    }
    StepResult result = state.future.get();
    state.simTime += result.simDt;
    _impl->tickSolveMs = std::max(_impl->tickSolveMs, result.solveMs);
    applyResult(state, std::move(result.writeBack));
  }
  if (pending) {
    _impl->windowHeld += fixedDt;
    PhStepProfile::held(fixedDt * 1000.0);
    return;
  }
  _impl->countSolve();
  _impl->windowGone += fixedDt;

  _impl->scene->step(fixedDt);

  for (const auto *world : worlds) {
    const std::string requested = world->providerName();
    const auto provider = phPhysicsProvider(requested);
    if (!provider) {
      // Named backends come from plugins, so a scene can outlive the plugin
      // that ran it. Say so once instead of silently not simulating.
      if (_impl->warnedPhysics.insert(world->id()).second)
        PH_LOG_WARN("PhSceneRuntime: physics world '{}' asks for backend '{}', "
                    "which is not registered -- it will not simulate",
                    world->name(), requested);
      continue;
    }

    // Compare against the resolved name: an empty request follows the default
    // provider, which can change under us.
    const std::string backendName = provider->name();
    const bool profile = PhEnvironment::get("PH_DEBUG_PHYSPERF").has_value();
    const uint64_t snapshotStart = profile ? SDL_GetPerformanceCounter() : 0;
    auto &state = _impl->physicsWorlds[world->id()];
    // No solve is under way that reads the last one.
    const std::shared_ptr<PhPhysicsSceneSnapshot> snapshot =
        state.reader.read(*scene3d, *world, fixedDt);
    if (dropUnsupported(*snapshot, provider->capabilities(), world->id(),
                        world->name(), backendName)) {
      snapshot->structure = 0;
      state.reader.forget();
    }
    state.reader.endReached();
    const double snapshotMs =
        profile ? 1000.0 *
                      static_cast<double>(SDL_GetPerformanceCounter() -
                                          snapshotStart) /
                      static_cast<double>(SDL_GetPerformanceFrequency())
                : 0.0;

    // Every pending solve was collected above, so replacing a backend cannot
    // race its old world.
    if (!state.world || state.backendName != backendName) {
      state.world = provider->createWorld(snapshot->world);
      state.backendName = backendName;
    }
    if (!state.world)
      continue;

    // Launch the next step off the runtime thread while the world is idle, so a
    // heavy solve overlaps rendering instead of blocking it. syncFromScene
    // rebuilds the model when the topology changed, so it subsumes rebuild().
    // The task touches only the world -- never the scene -- so no data races
    // the runtime thread's snapshot build / writeback apply.
    const int substeps = std::max(1, snapshot->world.substeps);
    const double subDt = fixedDt / static_cast<double>(substeps);
    auto *w = state.world.get();
    const std::string worldName = world->name();
    auto payload = [w,
                    snap =
                        std::shared_ptr<const PhPhysicsSceneSnapshot>(snapshot),
                    substeps, subDt, fixedDt, profile, snapshotMs, worldName,
                    spent = std::move(state.spent)]() mutable {
      PhThread::setCurrentThreadPriority(PhThread::Priority::Low);
      const int64_t beganNs = PhHostClock::now();
      // Debug aid: PH_DEBUG_PHYSPERF=1 logs, once per sim-second, how the
      // frame budget splits across buildPhysicsSnapshot (scene tree walk, main
      // thread, timed by the caller above), syncFromScene (rebuild-if-needed +
      // control/kinematic push) and the accumulated step() calls -- the two
      // phases actually run on this off-thread task. Reach for this before
      // mj_step-level profiling: a snapshot/sync cost dominating over step()
      // means the bottleneck is the scene-side pipeline, not the physics solve
      // itself (this is how the MuJoCo per-frame model-recompile regression was
      // first suspected, before the fingerprint-jitter root cause was found).
      uint64_t t0 = 0, t1 = 0, t2 = 0;
      if (profile)
        t0 = SDL_GetPerformanceCounter();
      w->syncFromScene(*snap);
      if (profile)
        t1 = SDL_GetPerformanceCounter();
      for (int i = 0; i < substeps; ++i)
        w->step(subDt);
      if (profile)
        t2 = SDL_GetPerformanceCounter();
      StepResult result;
      result.simDt = fixedDt;
      result.writeBack = std::move(spent);
      result.writeBack.clear();
      w->writeBack(result.writeBack);
      result.solveMs = static_cast<double>(PhHostClock::now() - beganNs) * 1e-6;
      if (profile) {
        const double freq = static_cast<double>(SDL_GetPerformanceFrequency());
        static std::unordered_map<std::string, double> lastLogSimTime;
        static double simClock = 0.0;
        simClock += fixedDt;
        double &last = lastLogSimTime[worldName];
        if (simClock - last >= 1.0) {
          last = simClock;
          const double syncMs = 1000.0 * (t1 - t0) / freq;
          const double stepMs = 1000.0 * (t2 - t1) / freq;
          PH_LOG_INFO("[PHYSPERF] {} snapshot={:.2f}ms sync={:.2f}ms "
                      "step={:.2f}ms ({} substeps) total={:.2f}ms",
                      worldName, snapshotMs, syncMs, stepMs, substeps,
                      snapshotMs + syncMs + stepMs);
        }
      }
      return result;
    };

    if (async) {
      state.future = std::async(std::launch::async, std::move(payload));
    } else {
      StepResult result = payload();
      state.simTime += result.simDt;
      _impl->tickSolveMs = std::max(_impl->tickSolveMs, result.solveMs);
      applyResult(state, std::move(result.writeBack));
    }
  }
  if (!async)
    _impl->countSolve();
}

void PhSceneRuntime::stepOnce() {
  if (!_impl->scene)
    return;
  const float fps = _impl->scene->resolvedFps();
  const double fixedDt = fps > 0.0f ? 1.0 / fps : 1.0 / 60.0;
  runTaskSync([this, fixedDt](PhScene &) {
    // On a thread of its own this may be between two steps.
    const PhStepProfile::Before before(_impl->profile);
    tickSimulation(fixedDt, false);
    _impl->steppedByHand = true;
  });
}

namespace {
double mixNow() {
  const auto *audio = PhEngine::instance().findSubsystem<PhAudioServer>();
  return audio ? audio->mixTime() : 0.0;
}
} // namespace

void PhSceneRuntime::applyControl(Control control, double late) {
  switch (control) {
  case Control::Start:
    // Only a cold start defines the baseline; resuming from pause keeps it.
    if (_impl->scene->sceneState() == PhScene::SceneState::Stopped) {
      _impl->scene->animationPreview().end();
      capturePlayBaseline();
      const PhShowClock::HeadStart ahead(
          std::max(_impl->show.begin(*_impl->scene), late));
      _impl->scene->start();
      _impl->player->started(false);
    }
    break;
  case Control::Stop:
    if (_impl->scene->sceneState() != PhScene::SceneState::Stopped)
      _impl->scene->stop();
    _impl->player->stopped(mixNow());
    _impl->hold.forget();
    restorePlayBaseline();
    // What prefabs and models show is in no baseline, and is made anew from
    // their files.
    PhPrefabUse::refreshAll(*_impl->scene);
    // Solver state was built from the played scene; the next start rebuilds it
    // from the restored one.
    _impl->physicsWorlds.clear();
    _impl->warnedPhysics.clear();
    _impl->tickSolveMs = 0.0;
    break;
  case Control::Pause:
    _impl->scene->pause();
    break;
  case Control::Resume:
    _impl->scene->resume();
    break;
  }
}

double PhSceneRuntime::takePlayerStep() {
  using Action = PhScenePlayer::Action;
  const double now = mixNow();
  const auto [action, late] =
      _impl->player->take(_impl->scene->sceneState(), now);
  switch (action) {
  case Action::None:
    return 0.0;
  case Action::Restart:
    applyControl(Control::Stop);
    [[fallthrough]];
  case Action::Start:
    applyControl(Control::Start, late);
    if (_impl->scene->sceneState() == PhScene::SceneState::Running)
      _impl->player->started(true, now - late);
    break;
  case Action::Stop:
    applyControl(Control::Stop);
    break;
  case Action::Pause:
    applyControl(Control::Pause);
    break;
  case Action::Resume:
    applyControl(Control::Resume);
    break;
  }
  refreshLifecycleSnapshot();
  publishObjectDirectory();
  return late;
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
    // Under the lock runTaskSync queues with: a caller arriving after this
    // sees the loop gone and runs its task where it is, and one already
    // waiting has its task -- and everything queued ahead of it -- run here,
    // now that nothing else touches the scene.
    std::vector<QueuedTask> stranded;
    {
      std::lock_guard lock(_impl->taskMutex);
      _impl->loopRunning.store(false, std::memory_order_release);
      if (_impl->syncWaiters > 0)
        stranded.swap(_impl->pendingTasks);
    }
    runTasks(stranded);
    _impl->threaded.store(false, std::memory_order_release);
  }
}

bool PhSceneRuntime::isThreaded() const {
  return _impl->threaded.load(std::memory_order_acquire);
}

PhSceneRuntime::StepTimes PhSceneRuntime::stepTimes() const {
  std::lock_guard lock(_impl->stepTimesMutex);
  return _impl->stepTimes;
}

PhStepProfile &PhSceneRuntime::profile() const { return _impl->profile; }

PhSceneRuntime *PhSceneRuntime::stepping() { return tStepping; }

float PhSceneRuntime::currentFPS() const {
  return _impl->currentFPS.load(std::memory_order_acquire);
}

PhFrameRatio PhSceneRuntime::targetFrameRatio() const {
  // Published by the runtime thread rather than read from the scene here: the
  // rate belongs to the scene, and scene objects are only touched on the thread
  // that owns them.
  const uint64_t packed = _impl->targetRatio.load(std::memory_order_relaxed);
  PhFrameRatio ratio;
  ratio.numerator = static_cast<int>(packed >> 32);
  ratio.denominator = static_cast<int>(packed & 0xffffffffu);
  return ratio;
}

float PhSceneRuntime::targetFPS() const {
  return static_cast<float>(targetFrameRatio().toFps());
}

void PhSceneRuntime::loopThread(std::stop_token stopToken) {
  {
    std::lock_guard lock(_impl->threadIdentityMutex);
    _impl->runtimeThreadId = std::this_thread::get_id();
  }
  RunningCommandHost commandHost(_impl->commandHost, _impl->commandDispatch);
  // It paces the scene by sleeping to each step (sleepUntil, followSource).
  PhThread::setCurrentThreadPunctual();

  const uint64_t frequency = SDL_GetPerformanceFrequency();
  uint64_t lastTime = SDL_GetPerformanceCounter();
  // When the current frame was due to start. Frames are scheduled from this and
  // not from when each one actually began, so a frame that starts a little late
  // does not push every frame after it: the error stays within a frame instead
  // of accumulating into a slower rate. 0 = no schedule yet (or unpaced).
  uint64_t frameDue = 0;
  // Whether the step about to run was scheduled by the display's refresh.
  bool displayScheduled = false;
  // The requests for a step this loop has taken one for (see below).
  uint64_t requestsSeen = 0;
  int64_t requestSeenNs = 0;
  // The step source's arrivals this loop has taken a step for (see below).
  uint64_t arrivalsSeen = 0;
  int64_t arrivalSeenNs = 0;
  bool steppedByArrival = false;
  // The loop does not start the scene: play state is driven by Control entries
  // (start/stop/pause/resume) so an opened scene renders while still Stopped.
  refreshLifecycleSnapshot();

  // Sleep until `deadline` (performance-counter ticks), running any task a
  // caller is waiting on meanwhile.
  const auto sleepUntil = [&](uint64_t deadline) {
    const uint64_t afterWork = SDL_GetPerformanceCounter();
    if (afterWork >= deadline)
      return;
    const uint64_t sleepNs =
        ((deadline - afterWork) * 1'000'000'000ull) / frequency;
    // A condition variable wakes too loosely to pace a frame, so it only
    // covers the stretch before the last couple of milliseconds, which
    // waitUntilCounter then hits exactly.
    const auto coarseDeadline = std::chrono::steady_clock::now() +
                                std::chrono::nanoseconds(sleepNs) -
                                std::chrono::milliseconds(2);
    for (;;) {
      std::unique_lock lock(_impl->taskMutex);
      if (!_impl->taskArrived.wait_until(lock, coarseDeadline, [this] {
            return _impl->syncWaiters > 0 && !_impl->pendingTasks.empty();
          }))
        break;
      std::vector<QueuedTask> tasks;
      tasks.swap(_impl->pendingTasks);
      lock.unlock();
      if (runTasks(tasks))
        _impl->ranSinceStep.store(true);
    }
    waitUntilCounter(deadline, frequency);
  };

  while (!stopToken.stop_requested()) {
    const uint64_t now = SDL_GetPerformanceCounter();
    // ⚠️ A step the display did not schedule is still the last step, and the
    // display's schedule goes on from it when it takes over again (its clock
    // locked again, its rate measured back within reach of the scene's).
    // Going on from the display's own last step instead, long past, the next
    // blank came out as the refresh just gone, and the scene stepped at once:
    // two steps in one refresh. A display measured close to the edge of the
    // scene's rate crossed it a few times a second.
    if (!displayScheduled)
      _impl->displayStepNs = PhHostClock::now();
    displayScheduled = false;
    double frameTime =
        static_cast<double>(now - lastTime) / static_cast<double>(frequency);
    lastTime = now;
    if (frameTime > 0.25)
      frameTime = 0.25;

    stepRuntime(frameTime);
    // What the step left for the main thread -- pictures for the outputs it
    // presents, the board's dependencies -- is taken now, not at its next look.
    PhEngine::instance().wake();

    // Pace the update thread to the target rate. Work in performance-counter
    // ticks and wait precisely: SDL_Delay(ms) truncates to whole milliseconds
    // and snaps to the OS scheduler granularity, so e.g. a 16.6ms frame
    // degrades to ~15.6ms/jitter. The target rate is owned by the scene;
    // reading it here (on the runtime thread) is safe and picks up property
    // edits applied in stepRuntime.
    const float target = _impl->scene->resolvedFps();

    // A scene drawing for a live picture is stepped by that picture: one step
    // for each frame, so none is drawn for twice or missed in steady running.
    // ⚠️ Not a clock locked to the frames. A step on a clock lands wherever the
    // clock says, and read "the newest frame" there; with a frame's arrival
    // jittering about that moment it takes the same one twice and then skips
    // one, and the picture stutters against the CG. Stepping as each arrives
    // has no such moment. A plate that stops is not waited for: the scene goes
    // back to its own rate until it returns. A tracker's samples step a scene
    // the same way (PhScene::hasStepSource).
    if (_impl->stepsOnRequest.load()) {
      constexpr int64_t kRequestsStalledNs = 250'000'000;
      bool asked = false;
      for (;;) {
        const uint64_t count = _impl->stepRequests.load();
        const int64_t nowNs = PhHostClock::now();
        if (count != requestsSeen) {
          requestsSeen = count;
          requestSeenNs = nowNs;
          asked = true;
          break;
        }
        if (stopToken.stop_requested() || !_impl->stepsOnRequest.load() ||
            nowNs - requestSeenNs > kRequestsStalledNs)
          break;
        sleepUntil(SDL_GetPerformanceCounter() + frequency / 2000);
      }
      if (asked) {
        frameDue = 0;
        _impl->countFrame(now, /*ownPace=*/false);
        continue;
      }
    }

    if (_impl->scene->hasStepSource()) {
      constexpr int64_t kArrivalsStalledNs = 250'000'000;
      for (;;) {
        const uint64_t count = _impl->scene->stepSourceCount();
        const int64_t nowNs = PhHostClock::now();
        if (count != arrivalsSeen) {
          arrivalsSeen = count;
          arrivalSeenNs = nowNs;
          steppedByArrival = true;
          break;
        }
        if (stopToken.stop_requested() ||
            nowNs - arrivalSeenNs > kArrivalsStalledNs) {
          steppedByArrival = false;
          break;
        }
        sleepUntil(SDL_GetPerformanceCounter() + frequency / 2000);
      }
      if (steppedByArrival) {
        frameDue = 0;
        _impl->countFrame(now, /*ownPace=*/false);
        continue;
      }
    }

    // A scene that waits for a source at its own rate is stepped by that
    // source, not by its own clock (see followSource).
    if (target > 0.0f) {
      const std::string source = pacingSource(target);
      if (!source.empty()) {
        followSource(source, target);
        frameDue = 0;
        _impl->countFrame(now);
        continue;
      }
    }

    // One that draws for a display at the display's rate is stepped by the
    // display's refresh, not by the computer's clock (see PhDisplayClock).
    if (target > 0.0f) {
      int refreshes = 0;
      if (auto clock = displayPacing(target, refreshes)) {
        const int64_t nowNs = PhHostClock::now();
        _impl->displayStepNs =
            clock->nextStep(_impl->displayStepNs, nowNs, refreshes);
        displayScheduled = true;
        frameDue = 0;
        if (const int64_t aheadNs = _impl->displayStepNs - nowNs; aheadNs > 0)
          sleepUntil(SDL_GetPerformanceCounter() +
                     static_cast<uint64_t>(static_cast<double>(aheadNs) *
                                           static_cast<double>(frequency) /
                                           1e9));
        _impl->countFrame(now);
        continue;
      }
    }

    if (target > 0.0f) {
      const uint64_t targetTicks = static_cast<uint64_t>(
          static_cast<double>(frequency) / static_cast<double>(target));
      // More than a whole frame behind (a hitch, a rate change, the first
      // frame): start the schedule over rather than rushing frames out to
      // catch up.
      if (frameDue == 0 || now - frameDue > targetTicks)
        frameDue = now;
      frameDue += targetTicks;
      sleepUntil(frameDue);
    } else {
      frameDue = 0;
    }

    _impl->countFrame(now);
  }

  // Loop teardown leaves the scene's play state intact (decoupled from the
  // thread); the owner stops/unloads the scene explicitly.
  refreshLifecycleSnapshot();

  {
    std::lock_guard lock(_impl->threadIdentityMutex);
    _impl->runtimeThreadId = {};
  }
}

namespace {

// A turn at the GPU, waited for as long as it takes.
std::unique_lock<std::timed_mutex> takeGpu() {
  PhStepProfile::Part waiting(PhStepPart::Gpu);
  return std::unique_lock(PhSceneRuntime::gpuRenderMutex());
}

} // namespace

void PhSceneRuntime::stepRuntime(double frameTime, bool advanceSimulation) {
  // Every path into a step comes through here, and here is the runtime thread
  // by definition -- which is the only thread allowed to ask the scene.
  RunningCommandHost commandHost(_impl->commandHost, _impl->commandDispatch);
  const Stepping stepping(this);
  const PhPicturesShown::Step drawing(_impl->picturesShown);
  const PhAudioStem::Joining sound(_impl->player->sound());
  // When this step began: what the room left for its views is counted from.
  const int64_t stepStartNs = PhHostClock::now();
  _impl->stepWaitedNs = 0;
  const float rate = _impl->scene->resolvedFps();
  PhStepProfile::Step profiled(_impl->profile, rate > 0.0f ? 1000.0 / rate : 0);
  const int64_t showNs = PhShowClock::now();
  // Every frame of a driven show is one step, solved within it: no picture of
  // it may depend on how long anything took.
  const bool driven = PhShowClock::isDriven();
  // So is one of a scene that is written down, but by its own clock.
  bool whole = driven;
  _impl->publishTargetRatio();
  std::vector<PhEventEnvelope> events;
  {
    std::lock_guard lock(_impl->taskMutex);
    _impl->pendingTasks.swap(_impl->processingTasks);
    // Taken with the tasks, under their lock: an event posted after a task is
    // never handled before it, even when both land while this step runs.
    events = _impl->eventQueue.take();
  }
  // Those that may have changed the scene.
  bool tasksRan = _impl->ranSinceStep.exchange(false);
  std::vector<TaskCompletion> taskCompletions;
  taskCompletions.reserve(_impl->processingTasks.size());
  for (auto &queued : _impl->processingTasks) {
    if (queued.run(*_impl->scene))
      tasksRan = true;
    if (queued.completion)
      taskCompletions.push_back(std::move(queued.completion));
  }
  _impl->processingTasks.clear();

  const bool eventsRan = !events.empty();
  for (const auto &event : events)
    _impl->scene->onSceneEvent(event);

  // Before anything asks whether the scene runs: one that is due starts in this
  // very step, which is as much longer as it is late.
  if (advanceSimulation)
    frameTime += takePlayerStep();
  _impl->hold.follow(*_impl->scene, *_impl->player->sound(), mixNow());

  const bool running =
      _impl->scene->sceneState() == PhScene::SceneState::Running;

  // A pause is to look at what led to it: what a scene is drawn again for
  // meanwhile would push that out.
  if (const bool byHand = std::exchange(_impl->steppedByHand, false);
      _impl->scene->sceneState() == PhScene::SceneState::Paused) {
    if (byHand)
      profiled.isAlone();
    else
      profiled.forget();
  }

  // What is linked is drawn as one, right in this step; and one whose value is
  // in another scene follows it while this one stands still. A scene that runs
  // sees to it as it steps.
  if (!running && _impl->scene->settleLinks(!tasksRan && !eventsRan))
    tasksRan = true;

  // A static, idle scene need not re-render: only redraw when it is animating
  // (running), holds live streaming content (video/webcam), or something may
  // have changed it this step (tasks/events, or a resource that was reloaded or
  // edited, or a font installed: which scenes show it is not known here).
  // Each picture of a frame is drawn, though nothing has moved since the last.
  const auto isLive = [&] {
    const PhPicturesShown::Look look(_impl->picturesShown);
    return _impl->scene->hasLiveContent();
  };
  const bool continuousRendering =
      running || isLive() || PhPictureSample::current().has_value();
  const uint64_t rebuilds =
      PhResource::rebuildCount() + PhFontSystem::revision();
  const bool resourcesRebuilt =
      std::exchange(_impl->rebuildsSeen, rebuilds) != rebuilds;
  bool sceneMaybeDirty =
      continuousRendering || tasksRan || eventsRan || resourcesRebuilt;
  if (running || tasksRan || eventsRan || resourcesRebuilt)
    _impl->picturesShown.moved();
  if (!driven)
    _impl->show.look(*_impl->scene);
  if (!running) {
    _impl->tickAccumulator = 0.0;
    // No stale blend targets while stopped/paused.
    for (auto &[_, state] : _impl->physicsWorlds)
      state.writer.rest();
  } else if (advanceSimulation) {
    if (!driven) {
      frameTime = _impl->show.step(frameTime);
      _impl->show.follow(*_impl->scene);
      whole = _impl->scene->takesWholeSteps();
      if (whole && rate > 0.0f)
        frameTime = 1.0 / rate;
    }
    // Drive the physics once per rendered frame, sized to the frame's actual
    // elapsed wall time (not the target rate): a scene that renders at its
    // resolvedFps advances by ~1/fps either way, but a scene too heavy to hit
    // that rate must still cover the wall time that really passed, or physics
    // runs in slow motion relative to everything else (a heavy scene that only
    // renders at 15fps was advancing by a fixed 1/60 per tick -- a quarter of
    // real speed -- regardless of how much time had actually elapsed). The
    // solve itself still runs off-thread (see tickSimulation): it consumes the
    // last finished step, then launches the next, so rendering never blocks on
    // it even as fixedDt grows to keep pace. The first tick has no measured
    // interval yet and takes a nominal step.
    const double fixedDt = frameTime > 0.0 ? frameTime : 1.0 / 60.0;
    tickSimulation(fixedDt, /*async=*/!whole);

    // Render the dynamic bodies at the interpolated pose between their last two
    // physics results. The blend advances with wall time over the measured
    // solve interval (not the fixed timestep), so an async solve that spans
    // several frames animates smoothly instead of holding then jumping.
    if (auto *scene3d = dynamic_cast<PhScene3d *>(_impl->scene.get());
        scene3d && !whole && !_impl->physicsWorlds.empty()) {
      const uint64_t now = SDL_GetPerformanceCounter();
      const double frequency =
          static_cast<double>(SDL_GetPerformanceFrequency());
      // In document order: a body may be under one of another world.
      for (const auto *world : scene3d->physicsWorlds())
        if (const auto state = _impl->physicsWorlds.find(world->id());
            state != _impl->physicsWorlds.end())
          state->second.writer.present(*scene3d, now, frequency);
    }
  }
  if (!driven)
    _impl->show.lead(*_impl->scene);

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
  // Whether what this scene draws goes out: through an output of its own, or
  // through a scene that shows it and has one (a 3D camera on a canvas that
  // goes to a projector). Either way its previews are held back below.
  const bool feedsOutput =
      std::any_of(requests.begin(), requests.end(),
                  [](const auto &request) {
                    return request.enabled &&
                           (!request.canvasId.empty() || request.eye.enabled);
                  }) ||
      PhSceneBoard::feedsOutput(_impl->scene->id());

  // Before anything is taken from another scene's pictures: let those scenes
  // finish their step of this moment first (see PhSceneBoard).
  if (!driven) {
    PhStepProfile::Part part(PhStepPart::Scenes);
    const int64_t waitStartNs = PhHostClock::now();
    waitForSources();
    _impl->stepWaitedNs += PhHostClock::now() - waitStartNs;
  }
  // What they have drawn only now is shown in this step, not in the next.
  if (!sceneMaybeDirty && _impl->picturesShown.isWatching() && isLive())
    sceneMaybeDirty = true;

  // ⚠️ No further ahead of the GPU than two steps. Nothing else holds a step
  // back from it: every submission below goes without waiting, and the step
  // runs on the clock. On a GPU slower than what the scene asks of it (a
  // 6670x1200 canvas with its mips, four movies and two other scenes on a
  // Radeon 780M), the steps queued up behind it without end -- each holding
  // its own backing of every cycled texture it drew into, the canvas's 43MB
  // among them -- and video memory ran out ~500MB/s until the device was
  // lost. Waited for outside the GPU lock, so only this scene waits.
  constexpr size_t kGpuStepsInFlight = 2;
  PhStepProfile::enter(PhStepPart::Gpu);
  while (_impl->stepFences.size() >= kGpuStepsInFlight) {
    _impl->stepFences.front()->wait();
    _impl->stepFences.pop_front();
  }

  // Content arrives on its own clock, so it is brought up to date once per step
  // -- before any view is drawn and whether or not any is. Doing it per view
  // would take one frame per view from a source with a playhead and show one of
  // them; doing it inside the render would freeze a hidden viewport's video
  // while its audio kept playing.
  {
    PhStepProfile::enter(PhStepPart::Gpu);
    std::lock_guard gpuLock(gpuRenderMutex());
    PhStepProfile::enter(PhStepPart::Content);
    if (_impl->scene->advanceContent(
            _impl->player->contentTime(PhShowClock::contentSeconds(showNs),
                                       frameTime, _impl->scene->sceneState())))
      sceneMaybeDirty = true;
  }
  // Where a pointer on what this step draws goes: as it now stands.
  _impl->scene->publishPointerRoutes();
  PhStepProfile::enter(PhStepPart::Drawing);

  // New render epoch: scene state is now fixed for this step, so each canvas
  // renders its master once and the requests below (viewport + outputs) share
  // it instead of re-rendering.
  _impl->scene->beginRenderEpoch();

  // What leaves the scene -- its outputs, its render textures, the feeds of
  // its cameras -- is drawn before the editor's views of it, and other scenes
  // are told the step is done as soon as that is submitted (publishShared).
  //
  // ⚠️ Not at the end of the step. A view is the costly part of a step -- a
  // render, then a read-back and a copy of the whole picture, ~5ms at 4K and
  // three times that when the machine is busy -- and nothing downstream waits
  // for it. Told after the views, a scene following this one stepped as late as
  // the views made it, a few milliseconds one frame and fifteen the next, and
  // the output met the frames at uneven intervals: two in one refresh of the
  // display, none in the next.
  std::stable_partition(
      requests.begin(), requests.end(), [](const auto &request) {
        return !request.canvasId.empty() || request.eye.enabled;
      });
  bool sharedPublished = false;
  const auto publishShared = [&] {
    if (sharedPublished)
      return;
    sharedPublished = true;

    // A canvas copying into a render texture is being shown whether or not
    // anything asked for this scene: a 3D material sampling the texture does
    // not open a viewport onto it. Free after an output already drew the
    // canvases this step -- the epoch guard turns the repeat into a no-op --
    // and a static scene draws nothing, only refreshing a target rebuilt
    // meanwhile.
    if (auto *sceneComposite =
            dynamic_cast<PhSceneComposite *>(_impl->scene.get());
        sceneComposite && sceneComposite->hasCanvasTargets()) {
      const auto gpuLock = takeGpu();
      if (auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>())
        if (auto *device = gs->device())
          if (auto cb = device->acquireCommandBuffer()) {
            sceneComposite->renderCanvasTargets(
                *cb, sceneMaybeDirty || !_impl->canvasTargetsDrawn);
            cb->submit(/*waitForIdle=*/false);
            _impl->canvasTargetsDrawn = true;
          }
    }

    // The same for a camera drawing into a render texture, or a feed: a
    // composite or a material showing it does not open a viewport onto this
    // scene. Skipped when the scene holds still -- unless a texture was
    // rebuilt and is empty.
    if (_impl->scene->hasOffscreenCameras()) {
      const auto gpuLock = takeGpu();
      const bool owed = sceneMaybeDirty || !_impl->offscreenCamerasDrawn ||
                        _impl->scene->offscreenTargetsStale();
      if (owed && _impl->scene->claimOffscreenFrame())
        if (auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>())
          if (auto *device = gs->device())
            if (auto cb = device->acquireCommandBuffer()) {
              _impl->scene->renderOffscreenCameras(*cb);
              cb->submit(/*waitForIdle=*/false);
              _impl->offscreenCamerasDrawn = true;
            }
    }

    // Everything another scene can take from this step is submitted: a scene
    // waiting to draw with it can go now.
    PhSceneBoard::stepped(_impl->scene->id());
  };

  // ⚠️ And the editor's views of a scene whose pictures go out wait for the
  // output to have presented them, half a frame at most (yieldToOutputs).
  // Drawing them at once took the GPU just as the scenes after this one and
  // the output came for it: the views held it for milliseconds at a time --
  // ten, now and then -- and a frame that met one landed in the display's
  // next refresh instead of this one, a frame shown twice. Afterwards, the
  // rest of the frame is theirs.
  //
  // Never past the point the view would no longer fit before the next step
  // (viewFits): the wait is the views', not the frame's.
  const uint64_t presentsBefore = PhSceneBoard::presentCount();
  const float stepFps = _impl->scene->resolvedFps();
  const int64_t framePeriodNs =
      static_cast<int64_t>(stepFps > 0.0f ? 1e9 / stepFps : 1e9 / 60.0);
  // A millisecond short of the next step: the room the views have.
  const int64_t viewsEndNs = stepStartNs + framePeriodNs - 1'000'000;
  // No scene need move smoother than this for a hand.
  const int64_t handPeriodNs = std::max<int64_t>(framePeriodNs, 16'666'667);
  const auto viewFits = [&](int64_t costNs) {
    return !feedsOutput || PhHostClock::now() + costNs < viewsEndNs;
  };
  bool yielded = false;
  const auto yieldToOutputs = [&](int64_t costNs) {
    if (yielded || !feedsOutput)
      return;
    yielded = true;
    const int64_t untilNs =
        std::min(PhHostClock::now() + framePeriodNs / 2, viewsEndNs - costNs);
    const int64_t waitNs = untilNs - PhHostClock::now();
    if (waitNs <= 0)
      return;
    PhStepProfile::Part part(PhStepPart::Outputs);
    const int64_t waitStartNs = PhHostClock::now();
    PhSceneBoard::waitForPresent(presentsBefore,
                                 std::chrono::steady_clock::now() +
                                     std::chrono::nanoseconds(waitNs));
    _impl->stepWaitedNs += PhHostClock::now() - waitStartNs;
  };

  // Publishes the picture a view drew into one of its shared textures, once
  // the GPU has finished drawing it -- waiting for that when asked to. False
  // while it has not.
  const auto publishSharedPicture = [&](RuntimeViewportRenderState &state,
                                        bool wait) {
    auto &writer = state.sharedWriter;
    if (!writer.publish(wait))
      return false;

    const auto &desc = writer.swapchain()->desc();
    auto frame = std::make_shared<PhSceneRenderFrame>();
    frame->viewportId = state.renderingRequest.viewportId;
    frame->frameIndex = writer.publishedFrameIndex();
    frame->width = static_cast<int>(desc.width);
    frame->height = static_cast<int>(desc.height);
    frame->sharedTargets = writer.swapchain();
    {
      std::lock_guard lock(_impl->renderMutex);
      state.latestFrame = std::move(frame);
    }
    state.lastRenderedRequest = state.renderingRequest;
    state.hasRenderedFrame = true;
    return true;
  };
  for (const auto &request : requests) {
    // Canvas-output requests size from the canvas itself, so they ignore the
    // request's width/height (which a viewport request requires to be > 0).
    const bool canvasOutput = !request.canvasId.empty();
    // The outputs are drawn; the views follow.
    if (!canvasOutput) {
      publishShared();
      PhStepProfile::enter(request.eye.enabled ? PhStepPart::Drawing
                                               : PhStepPart::Views);
    }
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

    // Pick up a pipelined read-back an earlier render left in flight. Views
    // render only when something changed, so the step after the last change
    // renders nothing -- and without this, that change would never be shown.
    // Never waits: not done yet means not done yet, and the next step asks
    // again.
    const int64_t collectStartNs = PhHostClock::now();
    const bool readbackCollected =
        !canvasOutput && (state.rendererComposite.collectReadback() ||
                          state.renderer2d.collectReadback() ||
                          state.renderer3d.collectReadback());
    const int64_t collectNs = PhHostClock::now() - collectStartNs;
    if (readbackCollected) {
      const PhImage *collected = state.rendererComposite.image();
      if (dynamic_cast<PhScene3d *>(_impl->scene.get()))
        collected = state.renderer3d.image();
      else if (dynamic_cast<PhScene2d *>(_impl->scene.get()))
        collected = state.renderer2d.image();
      if (collected) {
        auto frame = makeFrame(state.renderingRequest,
                               state.renderingRequest.eye.enabled
                                   ? state.renderingRequest.eye.tag
                                   : state.nextFrameIndex++,
                               *collected, state.framePool);
        {
          std::lock_guard lock(_impl->renderMutex);
          state.latestFrame = std::move(frame);
        }
        state.lastRenderedRequest = state.renderingRequest;
        state.hasRenderedFrame = true;
      }
    }

    // The same for a picture drawn into a shared texture, which is not the
    // view's to show until the GPU has finished drawing it. While it has not,
    // nothing else is drawn for the view: the next picture would only queue
    // behind this one. What changed meanwhile is owed.
    if (state.sharedWriter.isPending() &&
        state.sharedWriter.swapchain() == request.sharedTargets &&
        !publishSharedPicture(state, /*wait=*/false)) {
      if (sceneMaybeDirty || !sameRenderOutput(state.renderingRequest, request))
        state.previewOwed = state.isBehind = true;
      continue;
    }

    if (state.detail.isOwed(PhHostClock::now()))
      state.previewOwed = true;

    // The picture for this very request is already being read back: nothing
    // to render until it lands. Without this, a request that just changed (a
    // new selection) would look unrendered until its read-back arrived, and be
    // drawn again on every step in between.
    if (!canvasOutput && !sceneMaybeDirty && !state.previewOwed &&
        (state.rendererComposite.hasPendingReadback() ||
         state.renderer2d.hasPendingReadback() ||
         state.renderer3d.hasPendingReadback()) &&
        sameRenderOutput(state.renderingRequest, request))
      continue;

    // Skip re-rendering a static scene whose output cannot have changed.
    if (state.hasRenderedFrame && !sceneMaybeDirty && !state.previewOwed &&
        sameRenderOutput(state.lastRenderedRequest, request))
      continue;

    // A CPU-backed editor viewport is expensive (GPU readback, a copy of the
    // whole view -- 8 MB at 1080p, four times that on a 4K screen -- then a Qt
    // upload on the GUI thread). When what the scene draws goes out, keep that
    // output at the scene rate and preview it at 30 fps -- a camera preview as
    // much as the main view: it is the same render and read-back.
    //
    // ⚠️ A scene whose pictures another scene sends out counts as going out
    // too. Its previews cost the same, on the same GPU: a 3D scene's
    // full-rate preview kept the device busy for milliseconds at a time, and
    // the projector's frames -- the camera's own among them -- came late
    // behind it.
    //
    // Edits are held to that rate too. Exempting them meant that merely moving
    // the pointer over a selection -- every move is a task -- previewed at the
    // full scene rate: the step overran, the GUI thread stalled on uploads, and
    // the output dropped frames while the editor was being used. An edit still
    // shows within one preview interval: a held-back render is owed and goes
    // out as soon as the interval allows, live scene or not. Only a change to
    // the request itself (a resize) renders at once.
    //
    // ⚠️ And only when it fits in what is left of the frame (viewFits, and the
    // GPU lock taken by then -- below). A view drawn anyway ran the step past
    // the start of the next: a scene stepped by the display then missed a
    // refresh outright, a camera frame never drawn, and a scene following one
    // went on without it, putting out the frame before again. A view that does
    // not fit waits for a step with room -- but not for ever: one held back a
    // quarter of a second is drawn regardless.
    bool mayDefer = false;
    if (feedsOutput && !canvasOutput && state.hasRenderedFrame &&
        sameRenderOutput(state.lastRenderedRequest, request) &&
        state.lastRenderAttemptTick != 0) {
      const uint64_t sinceLast =
          SDL_GetPerformanceCounter() - state.lastRenderAttemptTick;
      if (sinceLast < SDL_GetPerformanceFrequency() / 30) {
        state.previewOwed = true;
        continue;
      }
      mayDefer = sinceLast < SDL_GetPerformanceFrequency() / 4;
      if (mayDefer && !viewFits(state.costNs)) {
        state.previewOwed = true;
        continue;
      }
    }
    state.previewOwed = false;
    const uint64_t previousAttemptTick = state.lastRenderAttemptTick;
    state.lastRenderAttemptTick = SDL_GetPerformanceCounter();
    state.renderingRequest = request;

    // Read back without waiting whenever a view re-renders the same request
    // because the scene changed under it -- an editor view or a camera preview
    // alike, both re-render on every pointer move. A synchronous read-back
    // waits for the whole GPU queue to drain -- every other scene's work and
    // every output's presents ahead of it, ~40ms on Direct3D 12 -- so a still
    // 3D scene dropped to ~25fps as soon as the mouse was over it, and further
    // with a camera preview open. The image arrives a step later instead,
    // picked up above. A live scene reads back that way throughout.
    //
    // A first frame, or a request for a different picture -- a resize, another
    // camera -- still waits: what the view has is then the wrong picture, not
    // merely an older one (a resized view would stretch the old size), so the
    // new one is published on this very step. A new selection or clear colour
    // does not: waiting there stalled the scene ~40ms on every selection click.
    const bool wrongPicture =
        !state.hasRenderedFrame ||
        !sameRenderShape(state.lastRenderedRequest, request);
    const bool pipelineReadback = continuousRendering || !wrongPicture;

    const uint64_t frameIndex =
        request.eye.enabled ? request.eye.tag : state.nextFrameIndex++;
    const PhImage *image = nullptr;
    std::shared_ptr<PhGpuTexture> canvasGpuTexture;
    int canvasGpuWidth = 0, canvasGpuHeight = 0;
    // Which of the view's shared textures the picture is drawn into (null: it
    // is read back instead), and whether it was drawn at all.
    PhGpuTexture *sharedTarget = nullptr;
    bool rendered = false;

    if (!canvasOutput && !request.eye.enabled)
      yieldToOutputs(state.costNs);
    const int64_t viewRenderNs = PhHostClock::now();

    // Hold the shared GPU lock only around the GPU work; the CPU frame copy
    // below runs outside it so other runtimes are not blocked by the memcpy.
    {
      std::unique_lock gpuLock(gpuRenderMutex(), std::defer_lock);
      bool isOurTurn = true;
      {
        PhStepProfile::Part waiting(PhStepPart::Gpu);
        if (!mayDefer)
          gpuLock.lock();
        else
          isOurTurn =
              gpuLock.try_lock_until(std::chrono::steady_clock::time_point(
                  std::chrono::nanoseconds(viewsEndNs - state.costNs)));
      }
      if (!isOurTurn) {
        // Someone else's GPU work ran long, and the view would no longer fit
        // behind it. Not an attempt: the quarter second still counts.
        state.lastRenderAttemptTick = previousAttemptTick;
        state.previewOwed = true;
        continue;
      }

      // A view that brought textures of its own is drawn into one of those,
      // and nothing is read back.
      if (!canvasOutput) {
        SharedTarget shared = SharedTarget::None;
        if (auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>())
          if (auto *device = gs->device())
            shared = acquireSharedTarget(state, request, *device, sharedTarget);
        if (shared == SharedTarget::Busy) {
          // The view has not taken what it was given yet. Not an attempt.
          state.lastRenderAttemptTick = previousAttemptTick;
          state.previewOwed = true;
          continue;
        }
        state.rendererComposite.setSharedTarget(sharedTarget);
        state.renderer2d.setSharedTarget(sharedTarget);
        state.renderer3d.setSharedTarget(sharedTarget);
      }

      if (auto *sceneComposite =
              dynamic_cast<PhSceneComposite *>(_impl->scene.get())) {
        if (!request.canvasId.empty()) {
          // Raw canvas output: render the master texture and share it directly
          // (zero-copy). Outputs composite on the GPU, so even one that ends up
          // sending pixels elsewhere reads back its own composited result
          // rather than this.
          // The canvas may show other canvases of this scene, and nothing
          // else may be asking for them -- a projector does not need a
          // viewport open. Free when one is: the epoch guard makes the repeat
          // a no-op.
          if (auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>())
            if (auto *device = gs->device())
              if (auto cb = device->acquireCommandBuffer()) {
                sceneComposite->renderCanvases(*cb);
                cb->submit(/*waitForIdle=*/false);
              }
          for (auto *node : sceneComposite->canvases()) {
            if (node->id() != request.canvasId)
              continue;
            if (auto *canvas = node->getComponent<PhCanvasLayerComponent>())
              canvasGpuTexture =
                  canvas->renderToTexture(canvasGpuWidth, canvasGpuHeight);
            break;
          }
        } else {
          std::vector<PhLayer *> selectedNodes;
          selectedNodes.reserve(request.selectedObjectIds.size());
          for (const auto &id : request.selectedObjectIds)
            if (auto *node = findSceneObjectById<PhLayer>(*sceneComposite, id))
              selectedNodes.push_back(node);

          state.rendererComposite.setSize(request.width, request.height,
                                          request.pixelRatio);
          state.rendererComposite.setClearColor(sceneComposite->clearColor());
          state.rendererComposite.setPipelinedReadback(pipelineReadback);
          if (state.rendererComposite.render(*sceneComposite, selectedNodes)) {
            rendered = true;
            image = state.rendererComposite.image();
          }
        }
      } else if (auto *scene2d =
                     dynamic_cast<PhScene2d *>(_impl->scene.get())) {
        // A camera's picture when the request names one and is not the
        // editor's view; the editor's own view (with its gizmos) otherwise.
        auto *camera = request.cameraId.empty()
                           ? nullptr
                           : findSceneObjectById<PhCameraComponent2d>(
                                 *scene2d, request.cameraId);
        std::vector<PhNode2d *> selectedNodes;
        for (const auto &id : request.selectedObjectIds)
          if (auto *node = findSceneObjectById<PhNode2d>(*scene2d, id))
            selectedNodes.push_back(node);
        state.renderer2d.setSize(request.width, request.height,
                                 request.pixelRatio);
        state.renderer2d.setClearColor(request.clearColor);
        state.renderer2d.setPipelinedReadback(pipelineReadback);
        const bool ok =
            camera && !request.editorView
                ? state.renderer2d.render(*scene2d, *camera)
                : state.renderer2d.renderEditor(*scene2d, selectedNodes);
        if (ok) {
          rendered = true;
          image = state.renderer2d.image();
        }
      } else if (auto *scene3d =
                     dynamic_cast<PhScene3d *>(_impl->scene.get())) {
        // One id, resolved to whichever instrument it names. A panoramic
        // camera is not a PhCameraComponent3d -- it has no frustum -- but a
        // request still just says "render from this thing", so the request has
        // one field for it rather than one per kind.
        auto *camera = request.eye.enabled
                           ? eyeCamera(state, *scene3d, request)
                           : findSceneObjectById<PhCameraComponent3d>(
                                 *scene3d, request.cameraId);
        auto *panoramic =
            camera || request.eye.enabled
                ? nullptr
                : findSceneObjectById<PhPanoramicCameraComponent3d>(
                      *scene3d, request.cameraId);
        // Nor is a UV camera.
        auto *flat = camera || panoramic || request.eye.enabled
                         ? nullptr
                         : findSceneObjectById<PhUvCameraComponent3d>(
                               *scene3d, request.cameraId);
        if (panoramic || flat) {
          state.renderer3d.setSize(request.width, request.height);
          state.renderer3d.setClearColor(request.clearColor);
          state.renderer3d.setShadingMode(request.shadingMode);
          state.renderer3d.setPipelinedReadback(pipelineReadback);
          if (panoramic ? state.renderer3d.render(*scene3d, *panoramic)
                        : state.renderer3d.render(*scene3d, *flat)) {
            rendered = true;
            image = state.renderer3d.image();
          }
        } else if (camera) {
          std::vector<PhNode3d *> selectedNodes;
          selectedNodes.reserve(request.selectedObjectIds.size());
          for (const auto &id : request.selectedObjectIds)
            if (auto *node = findSceneObjectById<PhNode3d>(*scene3d, id))
              selectedNodes.push_back(node);

          state.renderer3d.setSize(request.width, request.height,
                                   request.pixelRatio);
          state.renderer3d.setClearColor(request.clearColor);
          state.renderer3d.setShadingMode(request.shadingMode);
          state.renderer3d.setPipelinedReadback(pipelineReadback);
          PhMovingDetail::Detail detail;
          if (request.editorView && !running && !driven) {
            detail = detailOf(state, *scene3d, *camera, request.quality,
                              _impl->lastStepNs > handPeriodNs, handPeriodNs);
          } else {
            state.detail = {};
            if (request.editorView)
              detail = PhMovingDetail::atRest(request.quality);
          }
          state.isBehind = false;
          state.renderer3d.setDetail(detail.coarseness, detail.resolution);
          // Both branches render from the camera the request named. Falling
          // back to the scene's own camera here would ignore a request that
          // asked for a particular one -- and the guard above already required
          // it to resolve, so there would be nothing to fall back for.
          const bool ok = request.editorView
                              ? state.renderer3d.renderEditor(*scene3d, *camera,
                                                              selectedNodes)
                              : state.renderer3d.render(*scene3d, *camera);
          if (ok) {
            rendered = true;
            image = state.renderer3d.image();
          }
        }
      }

      if (sharedTarget) {
        // image() is whatever was last read back, not this picture.
        image = nullptr;
        if (rendered)
          state.sharedWriter.commit(frameIndex);
        else
          state.sharedWriter.cancel();
      }
    }

    if (sharedTarget) {
      // Shown on this very step when what the view has is the wrong picture
      // (see wrongPicture above), and a step later otherwise -- the GPU
      // finishes it while the scene gets on with the next.
      // An eye's is shown at once as well: a step later is a frame the headset
      // has to make up for.
      if (rendered && (!pipelineReadback || request.eye.enabled))
        publishSharedPicture(state, /*wait=*/true);
    } else if (!canvasOutput && (state.rendererComposite.readbackSkipped() ||
                                 state.renderer2d.readbackSkipped() ||
                                 state.renderer3d.readbackSkipped())) {
      // A read-back dropped because the previous one was still in flight: this
      // render's picture will never arrive, so render again on a later step
      // even if nothing changes in between -- otherwise the last change before
      // the input stopped could be the one left unshown.
      state.previewOwed = state.isBehind = true;
    }

    if (canvasGpuTexture) {
      auto frame = std::make_shared<PhSceneRenderGpuFrame>();
      frame->viewportId = request.viewportId;
      frame->frameIndex = frameIndex;
      frame->width = canvasGpuWidth;
      frame->height = canvasGpuHeight;
      frame->stamp = canvasGpuTexture->contentStamp();
      frame->texture = std::move(canvasGpuTexture);
      {
        std::lock_guard lock(_impl->renderMutex);
        state.latestGpuFrame = std::move(frame);
      }
      PhSceneBoard::framePublished();
      state.lastRenderedRequest = request;
      state.hasRenderedFrame = true;
    } else if (image) {
      // Build the frame first: the copy out of the render target is the
      // expensive half, and no reader needs the lock held for it.
      auto frame = makeFrame(request, frameIndex, *image, state.framePool);
      {
        std::lock_guard lock(_impl->renderMutex);
        state.latestFrame = std::move(frame);
      }
      state.lastRenderedRequest = request;
      state.hasRenderedFrame = true;
    }
    if (!canvasOutput) {
      // Its read-back's pick-up, made at the top of this step, and the render
      // and copy since: a peak, decaying a tenth a step it is not reached.
      const int64_t cost = collectNs + (PhHostClock::now() - viewRenderNs);
      state.costNs = std::max(cost, state.costNs - state.costNs / 10);
    }
  }

  PhStepProfile::enter(PhStepPart::Drawing);
  publishShared(); // a scene with no views
  PhStepProfile::enter(PhStepPart::Rest);

  // Where this step's GPU work ends: an empty submission, queued behind all of
  // it, for the next steps to wait on (above).
  if (auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>())
    if (auto *device = gs->device())
      if (auto cb = device->acquireCommandBuffer())
        if (auto fence = cb->submitAndAcquireFence())
          _impl->stepFences.push_back(std::move(fence));

  _impl->scene->flushPendingDeletions();
  sendLinkEdits();

  // Republish the lifecycle snapshot and object directory only when the scene
  // may have changed this step. An idle, static scene would otherwise rebuild a
  // full reflected directory DTO every frame for no reason. Live content
  // changes what it reports while stopped too (a retarget's `tracking`, read
  // by a graph in another scene through the directory).
  const uint64_t publishTick = SDL_GetPerformanceCounter();
  const double sincePublishMs =
      _impl->lastDirectoryPublishTick == 0
          ? 1e9
          : static_cast<double>(publishTick - _impl->lastDirectoryPublishTick) /
                static_cast<double>(SDL_GetPerformanceFrequency()) * 1000.0;
  if (continuousRendering || tasksRan || eventsRan) {
    refreshLifecycleSnapshot();
    // Rebuilding the reflected object-directory DTO for every node each frame
    // is a real per-frame cost. Panels (outliner/property) don't need 60 Hz, so
    // during continuous rendering throttle the pure-motion refresh to ~15 Hz
    // -- but publish immediately for edits (tasks/events) and for an idle
    // scene, so user changes reflect without lag. Live media also renders
    // continuously while the scene is stopped; rebuilding the directory on
    // every video frame would otherwise throttle that playback.
    if (!continuousRendering || tasksRan || eventsRan || driven ||
        sincePublishMs >= 66.0) {
      publishObjectDirectory();
      _impl->lastDirectoryPublishTick = publishTick;
    }
  } else if (sincePublishMs >= 66.0 && _impl->objectDescriber.isBehind()) {
    // What the last change may have done to more than there was time to look
    // at.
    publishObjectDirectory(/*isRest=*/true);
    _impl->lastDirectoryPublishTick = publishTick;
  }

  checkModified(running || tasksRan || eventsRan);

  // A queued UI refresh must only run after the directory reflects the task
  // it follows. Invoking it from inside the task races this publish on a
  // threaded runtime and can put a stale property value back into the editor.
  for (auto &completion : taskCompletions)
    completion();

  _impl->countStep(stepStartNs);
}

std::shared_ptr<PhDisplayClock>
PhSceneRuntime::displayPacing(float fps, int &refreshes) const {
  auto clock = PhSceneBoard::displayClockOf(_impl->scene->id());
  if (!clock || !clock->locked())
    return nullptr;
  // A step of one refresh, or of a few: 30fps on a 60Hz display steps on every
  // other blank. Within 0.6%, so that 60 on a 59.94Hz display follows it --
  // the scene's motion is timed by the step's measured length, so it runs no
  // slower for it -- and a rate that is really another one does not.
  const double step = 1e9 / fps;
  const double period = static_cast<double>(clock->periodNs());
  const double multiple = std::round(step / period);
  if (multiple < 1.0 || multiple > 4.0 ||
      std::abs(step - multiple * period) > step * 0.006)
    return nullptr;
  refreshes = static_cast<int>(multiple);
  return clock;
}

std::string PhSceneRuntime::pacingSource(float fps) const {
  for (const auto &upstream : PhSceneBoard::upstreamsOf(_impl->scene->id()))
    if (upstream.policy == PhSceneSyncPolicy::Wait &&
        std::abs(PhSceneBoard::targetFps(upstream.upstreamSceneId) - fps) <
            0.01f)
      return upstream.upstreamSceneId;
  return {};
}

// ⚠️ Why a scene is stepped by its source rather than wait inside its own
// frame: two clocks at one rate keep whatever phase they started at, and a
// wait decided afresh every frame -- "is the source's last picture recent
// enough, or is its next one closer?" -- flips back and forth whenever that
// phase sits near the line between the two, which under real load it does.
// Every flip moved this scene's step by half a frame, and its output came out
// at intervals of a third and two thirds of a frame: a repeat and a skip per
// flip. Stepping right after the source finishes has no line to sit on.
//
// ⚠️ And a source that is late is still followed. The scene steps without it
// once it is half a frame late, but goes on waiting for it after that: one
// that came back to its own clock instead met the source's next step wherever
// that clock happened to be, up to a frame late, and stayed there. Only while
// the source does not step at all does the scene keep its own rate.
//
// ⚠️ Half a frame, not a quarter. Stepping without the source is itself a
// repeat of its picture, and a source a few milliseconds late is usually
// still in time for the display's refresh -- outputs aim their frames at its
// middle. At a quarter, a source behind by 4ms, which a busy machine does
// twice a second, made one.
void PhSceneRuntime::followSource(const std::string &source, float fps) {
  auto &seen = _impl->sourceSteps[source];
  const auto stalled =
      seen.timedOut && PhSceneBoard::stepCount(source) == seen.step;
  // A stalled source: a frame from when this scene's last step began, its own
  // rate. Otherwise half a frame past when the source's next step was due --
  // counted from the source's last one, not from this scene's.
  //
  // ⚠️ From this scene's own last step, a step of its that ran long -- an
  // editor view waiting on the GPU -- came back to find the deadline already
  // past, and stepped at once without the source's next picture, which was
  // a few milliseconds away: the frame before, put out again.
  const auto frame = std::chrono::nanoseconds(static_cast<int64_t>(1e9 / fps));
  const auto deadline =
      stalled ? _impl->followedAt + frame
              : std::chrono::steady_clock::time_point(std::chrono::nanoseconds(
                    PhSceneBoard::lastStepTimeNs(source))) +
                    frame * 3 / 2;
  const bool stepped = PhSceneBoard::waitForStep(source, seen.step, deadline);
  if (!stepped)
    seen.timedOut = true;
  // ⚠️ Keeping its own rate, the scene counts from when this step was due and
  // not from when the wait let go of it, as the loop's own schedule does. A
  // wait ends late, by an amount that is the system's to choose, and counted
  // from where it ended every frame was that much longer than a frame: a
  // millisecond on Windows, three on macOS -- 51 frames a second for 60.
  // Unless it is a whole frame late, which is a hitch to start over from
  // rather than catch up after.
  const auto now = std::chrono::steady_clock::now();
  const bool onSchedule = stalled && !stepped && now - deadline < frame;
  _impl->followedAt = onSchedule ? deadline : now;
}

void PhSceneRuntime::waitForSources() {
  const std::string sceneId = _impl->scene->id();
  const auto upstreams = PhSceneBoard::upstreamsOf(sceneId);
  const float fps = _impl->scene->resolvedFps();
  const int64_t periodNs =
      fps > 0.0f ? static_cast<int64_t>(1e9 / fps) : 16'666'667;
  // A source's last picture is this moment's if it finished within half a
  // frame; older than that, its next one is closer to now than its last, so
  // wait for that. Which is why the wait itself is bounded at a little over
  // half a frame: past that the source is not keeping up, and waiting longer
  // would only make this scene miss its own frame as well.
  const int64_t freshNs = periodNs / 2;
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::nanoseconds(periodNs * 6 / 10);

  // ⚠️ Once per source scene, not once per dependency: a scene showing two
  // things of another -- a camera and a render texture -- has two dependencies
  // on it. Taken one at a time, the first marked the source's fresh step seen
  // and the second, finding nothing new, waited for the step after it: most
  // of a frame on every step, and its picture a frame old.
  std::vector<std::string_view> handled;
  for (const auto &upstream : upstreams) {
    if (upstream.policy != PhSceneSyncPolicy::Wait)
      continue;
    const std::string &source = upstream.upstreamSceneId;
    if (std::find(handled.begin(), handled.end(), source) != handled.end())
      continue;
    handled.push_back(source);
    const uint64_t count = PhSceneBoard::stepCount(source);
    auto &seen = _impl->sourceSteps[source];
    // A source that let the last wait run out and has not stepped since is not
    // waited for again until it does: a stalled source must not cost this
    // scene half a frame on every step.
    if (seen.timedOut && count == seen.step)
      continue;
    const bool fresh =
        PhHostClock::now() - PhSceneBoard::lastStepTimeNs(source) < freshNs;
    if (count > seen.step && fresh) {
      seen.step = count; // a picture of this moment is already there
      seen.timedOut = false;
      continue;
    }
    // ⚠️ The next step, not merely one not yet seen: a step that finished just
    // after the previous one of ours is new to us, but a whole frame old.
    seen.timedOut = !PhSceneBoard::waitForStep(source, count, deadline);
    seen.step = PhSceneBoard::stepCount(source);
  }
}

void PhSceneRuntime::update() {
  if (_impl->threaded.load(std::memory_order_acquire))
    return;
  if (!_impl->scene)
    return;

  if (PhShowClock::isDriven()) {
    // The same moment again changes nothing but what has come since.
    const int64_t showNs = PhShowClock::now();
    const int64_t last = _impl->drivenLastNs.value_or(showNs);
    _impl->drivenLastNs = showNs;
    stepRuntime(static_cast<double>(showNs - last) * 1e-9, showNs > last);
    return;
  }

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
  _impl->countFrame(now);
  stepRuntime(frameTime);
}

void PhSceneRuntime::flush() {
  // Drain queued work at a safe point without advancing simulation time or the
  // frame-rate measurement; threaded runtimes drain themselves on their loop.
  if (_impl->threaded.load(std::memory_order_acquire))
    return;
  if (!_impl->scene)
    return;
  // Drain and render only: no wall time has passed, so charging the scene a
  // step here would make a property edit silently tick physics, and would make
  // stepOnce() advance twice (once for its queued task, once for this flush).
  stepRuntime(0.0, false);
}

void PhSceneRuntime::postEvent(PhEventEnvelope event) {
  _impl->eventQueue.enqueue(std::move(event));
}

void PhSceneRuntime::postTask(Task task) { postTask(std::move(task), {}); }

void PhSceneRuntime::postTask(Task task, TaskCompletion completion) {
  if (!task)
    return;
  std::lock_guard lock(_impl->taskMutex);
  _impl->pendingTasks.push_back(
      Impl::QueuedTask{std::move(task), std::move(completion)});
}

void PhSceneRuntime::postLook(Look look) {
  if (!look)
    return;
  std::lock_guard lock(_impl->taskMutex);
  _impl->pendingTasks.push_back(Impl::QueuedTask{.look = std::move(look)});
}

bool PhSceneRuntime::runTaskSync(Task task, Publish publish) {
  if (!task || !_impl->scene)
    return false;

  // The task, then what the next reader should see of it.
  auto run = [this, publish](Task &work) {
    {
      RunningCommandHost commandHost(_impl->commandHost,
                                     _impl->commandDispatch);
      const PhAudioStem::Joining sound(_impl->player->sound());
      work(*_impl->scene);
    }
    _impl->ranSinceStep.store(true);
    if (publish == Publish::Now) {
      refreshLifecycleSnapshot();
      publishObjectDirectory();
    }
  };

  if (_impl->threaded.load(std::memory_order_acquire)) {
    bool onRuntimeThread = false;
    {
      std::lock_guard lock(_impl->threadIdentityMutex);
      onRuntimeThread = _impl->runtimeThreadId == std::this_thread::get_id();
    }
    if (onRuntimeThread) {
      run(task);
      return true;
    }

    auto done = std::make_shared<std::promise<void>>();
    auto future = done->get_future();
    bool queued = false;
    {
      std::lock_guard lock(_impl->taskMutex);
      if (_impl->loopRunning.load(std::memory_order_acquire)) {
        ++_impl->syncWaiters;
        _impl->pendingTasks.push_back(QueuedTask{
            [this, run, task = std::move(task), done](PhScene &) mutable {
              {
                std::lock_guard lock(_impl->taskMutex);
                --_impl->syncWaiters;
              }
              try {
                run(task);
                done->set_value();
              } catch (...) {
                done->set_exception(std::current_exception());
              }
            },
            {}});
        queued = true;
      }
    }
    if (queued) {
      _impl->taskArrived.notify_one();
      future.get();
      return true;
    }
    // The loop is being torn down and nothing else touches the scene.
    run(task);
    return true;
  }

  postTask(std::move(task));
  flush();
  return true;
}

bool PhSceneRuntime::runTasks(std::vector<QueuedTask> &tasks) {
  if (tasks.empty())
    return false;
  RunningCommandHost commandHost(_impl->commandHost, _impl->commandDispatch);
  std::vector<TaskCompletion> completions;
  bool isChanged = false;
  for (auto &queued : tasks) {
    if (queued.run(*_impl->scene))
      isChanged = true;
    if (queued.completion)
      completions.push_back(std::move(queued.completion));
  }
  tasks.clear();
  // A completion reads the directory its task changed (see stepRuntime).
  if (!completions.empty()) {
    refreshLifecycleSnapshot();
    publishObjectDirectory();
    for (auto &completion : completions)
      completion();
  }
  return isChanged;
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
  postPropertyEdits(
      sessionId,
      [builder = std::move(builder)](PhScene &scene) {
        std::vector<PhScenePropertyEdit> edits;
        if (auto edit = builder(scene))
          edits.push_back(std::move(*edit));
        return edits;
      },
      commandServer, enforceLock);
}

void PhSceneRuntime::postPropertyEdits(uint64_t sessionId,
                                       PropertyEditsBuilder builder,
                                       PhCommandServer *commandServer,
                                       bool enforceLock, std::string label) {
  if (!builder)
    return;
  postTask([this, sessionId, builder = std::move(builder), commandServer,
            enforceLock, label = std::move(label)](PhScene &scene) mutable {
    auto edits = builder(scene);
    // Edit lock: reject editor-driven property edits the object's locks
    // cover (isPropertyLocked; the lock itself is never covered, so unlock is
    // never trapped). Runtime/graph-driven edits (enforceLock=false) bypass it.
    std::erase_if(edits, [enforceLock](const PhScenePropertyEdit &edit) {
      auto *target = edit.target.get();
      if (!target)
        return true;
      auto *so = dynamic_cast<PhNode *>(target);
      return enforceLock && so && so->isPropertyLocked(edit.name);
    });
    if (edits.empty())
      return;

    // Each edit is discrete; together they are one step to undo.
    if (label.empty())
      label = "Set " + edits.front().name;

    if (sessionId != 0) {
      auto &session = _impl->propertyEditSessions[sessionId];
      // In a gesture the session makes its one step when it ends; outside one
      // each edit is a command, and the group makes them one step all the same.
      PhCommandGroupScope group(session.active() ? nullptr : commandServer,
                                edits.size(), label);
      for (auto &edit : edits)
        session.apply(commandServer, edit.target.get(), std::move(edit.name),
                      std::move(edit.value));
      return;
    }

    // As in a snapshot, which has the texts and where they are.
    const bool saysWhere =
        std::ranges::any_of(edits, [](const PhScenePropertyEdit &edit) {
          return dynamic_cast<const PhLayer *>(edit.target.get());
        });
    PhCommandGroupScope group(commandServer, edits.size(), label);
    for (auto &edit : edits) {
      PhPropertyEditSession session;
      if (saysWhere)
        session.leaveLayers();
      session.apply(commandServer, edit.target.get(), std::move(edit.name),
                    std::move(edit.value));
    }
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

void PhSceneRuntime::setStepsOnRequest(bool on) {
  _impl->stepsOnRequest.store(on);
}

void PhSceneRuntime::requestStep() { _impl->stepRequests.fetch_add(1); }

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

PhScene *PhSceneRuntime::scene() const { return _impl->scene.get(); }

std::vector<PhSceneRenderRequest> PhSceneRuntime::renderRequests() const {
  std::vector<PhSceneRenderRequest> requests;
  std::lock_guard lock(_impl->renderMutex);
  for (const auto &[_, state] : _impl->renderStates)
    if (state.request.enabled && !state.removePending)
      requests.push_back(state.request);
  return requests;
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
    snapshot.sceneId = _impl->scene->id();
    snapshot.sceneType = _impl->scene->sceneType();
    snapshot.sceneState = _impl->scene->sceneState();
    snapshot.loaded = _impl->scene->isLoaded();
    snapshot.autoStart = _impl->scene->autoStart();
    snapshot.plays = _impl->scene->plays();
  }
  const PhScene::SceneState state = snapshot.sceneState;
  bool changed = false;
  {
    std::lock_guard lock(_impl->lifecycleMutex);
    changed = _impl->lifecycleSnapshot.sceneState != state;
    _impl->lifecycleSnapshot = std::move(snapshot);
  }
  if (!changed)
    return;
  std::function<void(PhScene::SceneState)> callback;
  {
    std::lock_guard lock(_impl->modifiedCallbackMutex);
    callback = _impl->stateCallback;
  }
  if (callback)
    callback(state);
}

void PhSceneRuntime::setStateCallback(
    std::function<void(PhScene::SceneState)> callback) {
  std::lock_guard lock(_impl->modifiedCallbackMutex);
  _impl->stateCallback = std::move(callback);
}

void PhSceneRuntime::markSaved() {
  _impl->modifiedCheckOwed = false;
  _impl->lastModifiedCheckTick = SDL_GetPerformanceCounter();
  PhArchive form = _impl->scene ? _impl->scene->saveArchive() : PhArchive();
  if (form.isNull())
    _impl->savedForm.reset();
  else
    _impl->savedForm = std::move(form);
  _impl->setModified(false);
}

bool PhSceneRuntime::refreshModified() {
  if (!_impl->savedForm || !_impl->scene)
    return false;
  _impl->modifiedCheckOwed = false;
  _impl->lastModifiedCheckTick = SDL_GetPerformanceCounter();
  const PhArchive form = _impl->scene->saveArchive();
  _impl->scene->formChanged(form);
  const bool now = !(form == *_impl->savedForm);
  _impl->modifiedCheckTicks =
      SDL_GetPerformanceCounter() - _impl->lastModifiedCheckTick;
  _impl->setModified(now);
  return now;
}

void PhSceneRuntime::changeWithoutEdit(const std::function<void()> &change) {
  const bool held = _impl->savedForm && !refreshModified();
  change();
  if (held)
    markSaved();
}

bool PhSceneRuntime::isModified() const { return _impl->modified.load(); }

void PhSceneRuntime::setModifiedCallback(
    std::function<void(bool modified)> callback,
    std::function<bool()> isWanted) {
  std::lock_guard lock(_impl->modifiedCallbackMutex);
  _impl->modifiedCallback = std::move(callback);
  _impl->modifiedIsWanted = std::move(isWanted);
}

void PhSceneRuntime::checkModified(bool changed) {
  if (!_impl->savedForm)
    return;
  const uint64_t now = SDL_GetPerformanceCounter();
  if (changed) {
    _impl->lastChangeTick = now;
    if (!std::exchange(_impl->modifiedCheckOwed, true))
      _impl->firstChangeTick = now;
  }
  if (!_impl->modifiedCheckOwed)
    return;
  // Stopping puts back what the play changes: asked again then.
  if (_impl->playBaseline)
    return;

  const uint64_t frequency = SDL_GetPerformanceFrequency();
  // Never much of the time there is, however big the scene is.
  if (now - _impl->lastModifiedCheckTick <
      std::max(frequency / 4, _impl->modifiedCheckTicks * 30))
    return;
  // What uses the asset this is open on follows the edits as they are made.
  if (!_impl->scene->editedResource()) {
    std::function<bool()> isWanted;
    {
      std::lock_guard lock(_impl->modifiedCallbackMutex);
      isWanted = _impl->modifiedIsWanted;
    }
    if (isWanted && !isWanted())
      return;
    // Once the hand rests: a whole big scene written in the midst of a drag, or
    // of a look around, is a picture that comes late. What never rests (a show
    // that plays on) is looked at now and then all the same.
    if (now - _impl->lastChangeTick < frequency / 4 &&
        now - _impl->firstChangeTick <
            std::max(frequency, _impl->modifiedCheckTicks * 300))
      return;
  }
  refreshModified();
}

// ⚠️ From a step only, never as the directory is published: that also happens
// as a scene is registered, under the server's lock.
void PhSceneRuntime::sendLinkEdits() {
  const std::vector<PhLinkEdit> edits = _impl->scene->takeLinkEdits();
  if (edits.empty())
    return;
  auto *server = PhEngine::instance().findSubsystem<PhSceneServer>();
  for (const PhLinkEdit &edit : edits)
    if (auto runtime =
            server ? server->findRuntimeForObject(edit.objectId) : nullptr)
      runtime->postTask([edit](PhScene &scene) {
        edit.apply(scene.findObjectById(edit.objectId));
      });
    else
      edit.apply(nullptr);
}

void PhSceneRuntime::publishObjectDirectory(bool isRest) {
  if (!_impl->scene)
    return;
  // What the expressions of a scene that does not run come to: a panel reads
  // it here, right after the edit, undo or load that changed it.
  // While it plays, what is linked is brought together for the same reason.
  if (_impl->scene->sceneState() == PhScene::SceneState::Stopped)
    _impl->scene->previewExpressions();
  else
    _impl->scene->settleLinks();
  // A few in a hundred of the time there is, unless it is no matter how long a
  // step takes, and what it shows may not hang on that.
  PhSceneObjectDescriber::Limit limit;
  if (!PhShowClock::isDriven())
    limit = {.time = std::chrono::milliseconds(1),
             .changesWait =
                 _impl->scene->sceneState() == PhScene::SceneState::Running,
             .isRest = isRest};
  auto directory = std::make_shared<PhSceneObjectDirectory>(
      _impl->objectDescriber.describe(*_impl->scene, limit));

  // The scene's cameras, for layers in other scenes to choose from (see
  // PhCameraFeed::publishCameras for why they are not read from here).
  PhCameraFeed::publishCameras(_impl->scene->id(),
                               _impl->scene->feedCameras(*directory));

  // A graph does not say what came or went.
  const std::vector<PhTransportProvider *> transports =
      _impl->scene->rootSceneNode()
          ? *_impl->transports.of<PhTransportProvider, PhTransportProvider>(
                *_impl->scene)
          : PhTimelinePlayer::providersIn(*_impl->scene);
  std::vector<std::string> scenesPlayed;
  double longest = 0.0;
  bool hasEnded = false;
  bool goesOn = false;
  for (const PhTimelinePlayer *timeline :
       PhTimelinePlayer::timelinesOf(transports)) {
    std::ranges::move(timeline->scenesPlayed(),
                      std::back_inserter(scenesPlayed));
    longest = std::max(longest, timeline->duration());
    // One that loops has no end to wait for.
    if (!timeline->loop()) {
      hasEnded |= timeline->playbackState() == PhPlaybackState::Ended;
      goesOn |= timeline->playbackState() == PhPlaybackState::Playing;
    }
  }
  const bool isOver =
      hasEnded && !goesOn &&
      _impl->scene->sceneState() == PhScene::SceneState::Running;

  // What every scene's dependencies are worked out from (PhSceneBoard).
  PhSceneBoard::publishScene(
      {_impl->scene->id(), _impl->scene->name(), _impl->scene->sceneType(),
       _impl->scene->resolvedFps(), _impl->scene->waitForSources(),
       _impl->scene->followDisplay(), directory, _impl->player,
       std::move(scenesPlayed), longest, isOver});

  std::lock_guard lock(_impl->objectDirectoryMutex);
  _impl->latestObjectDirectory = std::move(directory);
}
