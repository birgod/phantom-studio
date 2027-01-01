#pragma once

#include "core/PhColor.hpp"
#include "core/PhFrameRate.hpp"
#include "core/PhFrameStamp.hpp"
#include "core/PhRef.hpp"
#include "event/PhEvent.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "render/PhShadingMode.hpp"
#include "render/PhViewQuality.hpp"
#include "scene/PhScene.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

class PhCommandServer;
class PhDisplayClock;
struct PhPhysicsCapabilities;
struct PhPhysicsSceneSnapshot;
class PhObject;
class PhGpuTexture;
class PhGpuSharedSwapchain;
class PhStepProfile;
struct PhSceneObjectDirectory;

// Draws from here, with this lens, instead of from a camera in the scene: an
// eye of a headset, where the place is known only as the picture is about to be
// drawn and has changed by the next one. The request is set anew for each of
// them.
struct PH_API PhSceneRenderEye {
  bool enabled = false;
  // Where the eye is on the node `cameraId` names (empty: in the world). In the
  // scene's axes, looking along +z as a camera does; the node's scale scales
  // the distance between the eyes with everything else.
  PhMatrix4f anchorFromEye = PhMatrix4f::Identity();
  PhCameraIntrinsics lens;
  float nearPlane = 0.05f;
  float farPlane = 1000.0f;
  // Which place this is: the picture drawn from it is published as this frame
  // (PhGpuSharedSwapchain::Shown::frameIndex). Whoever asks can so tell where a
  // picture was drawn from, however late it comes. A new one draws anew,
  // whether or not anything in the scene changed.
  uint64_t tag = 0;
};

struct PH_API PhSceneRenderRequest {
  uint64_t viewportId = 0;
  int width = 0;
  int height = 0;
  // How many of those pixels make one of the editor's view, by which its
  // gizmos, its input and the scale of a 2D scene go: more than one on an
  // enlarged screen.
  float pixelRatio = 1.0f;
  PhColor clearColor{0.0f, 0.0f, 0.0f, 1.0f};
  std::string cameraId;
  std::vector<std::string> selectedObjectIds;
  bool editorView = true;
  bool enabled = true;
  // How this viewport shades its geometry. Per-viewport, like the camera: two
  // views of one scene can differ.
  PhShadingMode shadingMode = PhShadingMode::Full;
  // And how much of it the editor's own view of a 3D scene may leave out.
  PhViewQuality quality = PhViewQuality::Auto;
  // When set, the frame is the raw master texture of this 2D canvas node
  // (no editor compositing / pan-zoom), at the canvas's native resolution,
  // published as a GPU texture (zero-copy). Used by outputs; width/height are
  // ignored for sizing.
  std::string canvasId;
  // Textures of the view's own, on its own GPU device, to draw the picture
  // into instead of reading it back: the view then shows what the runtime
  // drew without it ever passing through CPU memory (PhGpuSharedSwapchain).
  // They have to be width x height. When the engine's device cannot open them
  // the swapchain is marked rejected and the frames arrive as pixels after
  // all, so a view that offers these still has to take both.
  std::shared_ptr<PhGpuSharedSwapchain> sharedTargets;
  // Set for a picture from an eye, with cameraId the node it is on. Goes out as
  // soon as the GPU has drawn it, as the outputs do, ahead of the editor's
  // views.
  PhSceneRenderEye eye;
};

struct PH_API PhSceneRenderFrame {
  uint64_t viewportId = 0;
  uint64_t frameIndex = 0;
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgba;
  // Set instead of `rgba` when the picture was drawn into the request's
  // shared textures: it is whichever of them acquireForRead() gives next.
  std::shared_ptr<PhGpuSharedSwapchain> sharedTargets;

  bool isValid() const {
    return viewportId != 0 && width > 0 && height > 0 &&
           (!rgba.empty() || sharedTargets != nullptr);
  }
};

// A canvas master frame kept on the GPU (zero-copy output path). The texture is
// owned by the canvas component and shared here so it stays alive while the
// output present blits it on the main thread.
struct PH_API PhSceneRenderGpuFrame {
  uint64_t viewportId = 0;
  uint64_t frameIndex = 0;
  int width = 0;
  int height = 0;
  std::shared_ptr<PhGpuTexture> texture;
  // What the texture held when this frame was published, and where that began
  // (PhFrameStamp). Taken then: the texture is drawn into again by the next
  // step, and the output's statistics are about this frame.
  PhFrameStamp stamp;

  bool isValid() const {
    return viewportId != 0 && width > 0 && height > 0 && texture != nullptr;
  }
};

struct PH_API PhScenePropertyEdit {
  PhRef<PhObject> target;
  std::string name;
  PhVariant value;
};

struct PH_API PhSceneLifecycleSnapshot {
  std::string sceneId;
  PhScene::SceneType sceneType = PhScene::SceneType::Custom;
  PhScene::SceneState sceneState = PhScene::SceneState::Stopped;
  bool loaded = false;
  bool autoStart = false;
  bool plays = true; // PhScene::plays
};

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
 * Advance the scene either by calling update() from an external loop
 * (non-threaded) or by enabling a background update thread via setThreaded().
 */
class PH_API PhSceneRuntime {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  using Task = std::function<void(PhScene &)>;
  using TaskCompletion = std::function<void()>;
  // Whether it changed anything.
  using Look = std::function<bool(PhScene &)>;
  using PropertyEditBuilder =
      std::function<std::optional<PhScenePropertyEdit>(PhScene &)>;
  using PropertyEditsBuilder =
      std::function<std::vector<PhScenePropertyEdit>(PhScene &)>;

  // Serializes all GPU render/download work across threads (runtime loop
  // threads, thumbnail worker). Hold it around any offscreen render.
  static std::timed_mutex &gpuRenderMutex();

  // What of the scene's objects is there to read at once: all, or none until
  // it is loaded, for one that is about to be and would be described twice.
  enum class Directory { Now, WhenLoaded };
  explicit PhSceneRuntime(std::shared_ptr<PhScene> scene,
                          Directory directory = Directory::Now);
  ~PhSceneRuntime();

  PhSceneRuntime(const PhSceneRuntime &) = delete;
  PhSceneRuntime &operator=(const PhSceneRuntime &) = delete;
  PhSceneRuntime(PhSceneRuntime &&) = delete;
  PhSceneRuntime &operator=(PhSceneRuntime &&) = delete;

  void start();
  void stop();
  void load();
  void unload();
  void pause();
  void resume();

  // Advance the simulation one fixed tick, play state notwithstanding. This is
  // the frame-by-frame transport: it runs the same body as a playing frame, so
  // physics advances too.
  void stepOnce();

  // Advance one frame for non-threaded use. No-op when threaded.
  void update();

  // Drain queued runtime work once for synchronous callers. This is the editor
  // safe point for non-threaded runtimes; threaded runtimes drain themselves.
  void flush();

  void postEvent(PhEventEnvelope event);
  void postTask(Task task);
  // The completion runs on the runtime thread after the task's step has
  // published its object directory. Use this when a reader must not observe
  // the pre-task directory snapshot.
  void postTask(Task task, TaskCompletion completion);
  // A task that often finds nothing to change, and says so. Every other one is
  // taken to have changed the scene: one that stands still is drawn and
  // published again for it.
  void postLook(Look look);
  // When a synchronous task's change reaches the object directory. Now: before
  // runTaskSync returns, for a caller that answers its next question from the
  // directory (a tool listing the scene). WithNextStep: the step that follows
  // publishes it, for a caller that makes many small calls, reads the live
  // objects rather than the directory, and should not rebuild it for each.
  enum class Publish { Now, WithNextStep };
  // Runs on the runtime thread and waits. Taken as soon as it arrives, not at
  // the next step; what the task throws is rethrown here.
  bool runTaskSync(Task task, Publish publish = Publish::Now);
  void beginPropertyEdit(uint64_t sessionId);
  // enforceLock gates the edit on the target's edit-lock. Editor-driven edits
  // pass true; runtime/graph-driven edits (e.g. Set Property node) pass false,
  // since the lock only blocks editing from the editor.
  void postPropertyEdit(uint64_t sessionId, PropertyEditBuilder builder,
                        PhCommandServer *commandServer,
                        bool enforceLock = true);
  // Several edits from one action -- the same row of every selected object --
  // as one step to undo (or, in a session, part of its one step), named
  // `label` in the history ("Set <first property>" when empty).
  void postPropertyEdits(uint64_t sessionId, PropertyEditsBuilder builder,
                         PhCommandServer *commandServer,
                         bool enforceLock = true, std::string label = {});
  void endPropertyEdit(uint64_t sessionId, PhCommandServer *commandServer);
  // What this property holds as the scene stops stays, for this once, where the
  // rest goes back to what it was before it played: something made by playing
  // (a recording). Its getter has to hand out a value of its own. Runtime
  // thread.
  void keepThroughStop(const std::string &objectId,
                       const std::string &property);
  // Steps once per requestStep() for as long as this is on, instead of on the
  // scene's own clock: whatever draws for a clock it cannot be told about (a
  // headset's) says when. Requests that stop coming for a quarter of a second
  // are not waited for: the scene goes back to its own rate until they return.
  void setStepsOnRequest(bool on);
  void requestStep();

  void setRenderRequest(PhSceneRenderRequest request);
  void removeRenderRequest(uint64_t viewportId);
  // The views currently asking to be drawn -- what the editor shows.
  std::vector<PhSceneRenderRequest> renderRequests() const;
  std::shared_ptr<const PhSceneRenderFrame>
  latestFrame(uint64_t viewportId) const;
  std::shared_ptr<const PhSceneRenderGpuFrame>
  latestGpuFrame(uint64_t viewportId) const;
  std::shared_ptr<const PhSceneObjectDirectory> latestObjectDirectory() const;
  // The scene this runtime owns. For identity only -- touching the scene from
  // another thread is what the task queue is for.
  PhScene *scene() const;
  PhSceneLifecycleSnapshot lifecycleSnapshot() const;

  void setThreaded(bool threaded);
  bool isThreaded() const;

  // What its steps take of the time they have, over each half second. Any
  // thread.
  struct StepTimes {
    // From where a step begins to where it ends, less what it waited for
    // another scene or an output on purpose. Waiting for the GPU counts: a
    // GPU that is behind holds the scene up.
    float stepMs = 0.0f;
    float longestStepMs = 0.0f;
    // What the physics takes to solve one, beside the steps; 0: there is none.
    float solveMs = 0.0f;
    // How fast the scene goes, 1 being real time. One whose physics is not
    // done when the next step is due waits for it, in slow motion: neither its
    // rate nor what a step takes tells of that.
    float speed = 1.0f;
    // The steps took longer than a frame, or came at less than nine tenths of
    // the scene's rate although nothing outside it set the pace, or the scene
    // goes at less than nine tenths of its speed.
    bool isLate = false;
  };
  StepTimes stepTimes() const;
  // What they spend it on, for as long as somebody watches. Any thread.
  PhStepProfile &profile() const;
  // The one whose step is under way on this thread; null where none is.
  static PhSceneRuntime *stepping();

  // Measured loop rate, averaged over each half second. The target rate is
  // owned by the scene (resolvedFps), read on the runtime thread each step.
  float currentFPS() const;

  // The rate the scene is aiming for, i.e. the rate frames are published at.
  // Safe from any thread: the runtime thread publishes it.
  //
  // An output that has to declare a rate to something outside the engine asks
  // for the ratio, not the float: 59.94 is 60000/1001 and saying it in
  // floating point is saying a different number (see PhFrameRatio).
  PhFrameRatio targetFrameRatio() const;
  float targetFPS() const;

  // Drops what was done to the scene from the undo history: what those steps
  // hold is no longer in it, so undoing them would put back what has been
  // replaced. Runtime thread, or one that has stopped the loop.
  void forgetHistory();

  // Whether the scene still holds what its file does: whether saving it now
  // would write the same archive (PhScene::saveArchive) that was there when it
  // was opened or last saved. Compared by what would be written, not by what
  // was done to it, so an edit undone, or a play session rewound, is no change.
  //
  // Takes the scene as it is now as what its file holds. Called when it has
  // just been read or written. Runtime thread.
  void markSaved();
  // Compares now and returns the answer. Runtime thread.
  bool refreshModified();
  // Runs `change`, which nobody made as an edit (a plugin turned on makes what
  // the scene kept for it): a scene that held what its file does is still taken
  // to, though it may write it another way. Runtime thread.
  void changeWithoutEdit(const std::function<void()> &change);
  // The last answer, from any thread. False for a scene never marked saved.
  bool isModified() const;
  // Told, on the runtime thread, whenever the answer changes. The runtime asks
  // again by itself once what may have changed the scene (an edit, an event)
  // has rested for a moment, and a play that stopping puts back has stopped --
  // not while `isWanted` says that nobody would hear it.
  void setModifiedCallback(std::function<void(bool modified)> callback,
                           std::function<bool()> isWanted = {});
  // Told when the scene starts, stops, pauses or resumes, whoever asked it to
  // (the editor's buttons, a script, a remote tool). On the thread that
  // changed it.
  void setStateCallback(std::function<void(PhScene::SceneState)> callback);

private:
  // Play-state transitions. The threaded loop stays running independent of
  // these so an opened-but-stopped scene still renders; controls are queued for
  // the runtime thread (threaded) or applied inline (non-threaded).
  enum class Control { Start, Stop, Pause, Resume };
  bool postControl(Control control);
  // `late`: how long ago the scene should have started.
  void applyControl(Control control, double late = 0.0);
  // What the scene's player was told (PhScenePlayer), done now; how late.
  double takePlayerStep();

  void loopThread(std::stop_token stopToken);
  struct QueuedTask;
  // Runs queued tasks in order, then their completions once the directory
  // shows them. Runtime thread, or a thread that has stopped the loop. Whether
  // they may have changed the scene.
  bool runTasks(std::vector<QueuedTask> &tasks);
  // advanceSimulation=false drains queued work and renders without
  // stepping the simulation (see flush()).
  void stepRuntime(double frameTime, bool advanceSimulation = true);
  // Wait, within half a frame, for the scenes this one draws with to finish
  // their step of this moment (PhSceneBoard). Runtime thread.
  void waitForSources();
  // The display this scene is stepped by: the one it draws for, when that
  // refreshes at the scene's rate or a whole multiple of it (`refreshes` per
  // step). Null when it keeps its own clock.
  std::shared_ptr<PhDisplayClock> displayPacing(float fps,
                                                int &refreshes) const;
  // The source this scene is stepped by: one it waits for at its own rate.
  // Empty when it keeps its own clock.
  std::string pacingSource(float fps) const;
  // Wait for that source's next step: until half a frame after it was due,
  // or, while the source has stalled, a frame from when this scene's last
  // step began.
  void followSource(const std::string &source, float fps);
  // async: run the physics solve off the runtime thread (the running loop, so a
  // heavy solve doesn't block rendering). false runs it inline and applies the
  // result immediately -- for a single manual step of a non-running scene.
  void tickSimulation(double fixedDt, bool async = true);
  bool dropUnsupported(PhPhysicsSceneSnapshot &snapshot,
                       const PhPhysicsCapabilities &capabilities,
                       const std::string &worldId, const std::string &worldName,
                       const std::string &backendName);
  void refreshLifecycleSnapshot();
  void capturePlayBaseline();
  void restorePlayBaseline();
  // `isRest`: nothing happened since the last time, which had not the time to
  // look at all there is.
  void publishObjectDirectory(bool isRest = false);
  // Values for what is linked in other scenes, to their threads.
  void sendLinkEdits();
  // Compares the scene with its file again when a step may have changed it, at
  // a moment that is right: the whole scene is serialized to answer.
  void checkModified(bool changed);
};
