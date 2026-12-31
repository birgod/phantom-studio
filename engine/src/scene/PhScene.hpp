#pragma once

#include "core/PhFrameRate.hpp"
#include "core/PhObject.hpp"
#include "event/PhEvent.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhSceneColorMode.hpp"
#include "serialization/PhArchive.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class PhAnimationPreview;
class PhGpuCommandBuffer;
class PhResource;
class PhSceneNode;
class PhTreeChanges;
class PhTreePasses;
struct PhCameraFeedSource;
struct PhLinkEdit;
struct PhScenePointer;
struct PhSceneObjectDirectory;

class PH_API PhScene : public PhObject {
public:
  enum class SceneType { Scene3D, Scene2D, SceneComposite, SceneGraph, Custom };
  enum class SceneState { Stopped, Running, Paused };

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

  // The clip or timeline looked at in it, while it stands still.
  PhAnimationPreview &animationPreview() const;

  SceneType sceneType() const;
  SceneState sceneState() const;

  void setRenderTargetSize(uint32_t width, uint32_t height);
  uint32_t renderTargetWidth() const;
  uint32_t renderTargetHeight() const;

  virtual void onSceneEvent(const PhEvent &event);
  virtual void onSceneEvent(const PhEventEnvelope &event);

  virtual bool dispatchEvent(const PhEvent &event);
  virtual bool dispatchEvent(const PhEventEnvelope &event);
  virtual void flushPendingDeletions();

  // Flat list of addressable objects in the scene (nodes, components, ...),
  // used by editors to offer targets for cross-scene references. Default empty.
  virtual std::vector<PhObject *> collectObjects() const;
  // The root of the scene's node tree, for scenes that have one (3D,
  // Composite, 2D); null for one that does not (a graph).
  virtual PhSceneNode *rootSceneNode() const { return nullptr; }
  // Rises when a node or a component of that tree comes, goes or is moved: what
  // was found in it (its lights) is all there is while this is the same.
  uint64_t treeRevision() const;
  // Rises when one of them comes to take part or no longer does, is locked,
  // flagged, put in another layer, loaded or started, or the other way: which
  // of them are drawn stays while this and the one above do.
  uint64_t stateRevision() const;
  // Which nodes that was at, of each of the two; said by the nodes and the
  // components.
  PhTreeChanges &treeChanges() const;
  PhTreeChanges &stateChanges() const;
  // Where a node the editor adds under `parent` goes: what the editor's view
  // looks at (a 3D camera's pivot, the middle of a 2D view). Called once the
  // node is in the tree. Nothing by default.
  virtual void placeNewNode(PhSceneNode & /*parent*/,
                            PhSceneNode & /*node*/) const {}
  // Where among its siblings a node the editor adds goes; past the end
  // appends (in front of everything in a 2D tree, drawn in order).
  virtual size_t newNodeIndex() const { return SIZE_MAX; }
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
  // types walk their own objects. See PhNode::updateContent.
  virtual void updateContent() {}
  // The same, at `seconds` on the clock all scenes share. Every step of a
  // runtime does it, whether the scene plays or not. Whether that made anything
  // look another way that nobody edited (showExpressions).
  bool advanceContent(double seconds);
  // Works out the expressions on its objects (PhObjectExpressions) without
  // changing anything but what is linked, for the editor to show while the
  // scene is stopped.
  virtual void previewExpressions();
  // Has what prefabs make in a stopped scene be as its expressions have it at
  // the start: nobody sets it by hand there, and it is not saved. Whether
  // anything is another now.
  bool showExpressions();
  // Brings linked properties together after an edit, or, with
  // `ifOthersChanged`, after another scene said something new. Whether any was
  // set (PhExpressionRunner::settle).
  virtual bool settleLinks(bool ifOthersChanged = false);
  // What those of other scenes are to be set to, on their threads.
  virtual std::vector<PhLinkEdit> takeLinkEdits();
  // While anyone asks for it, each step of a scene that plays is as long as one
  // of its rate, and all of it is worked out before it is shown, however long
  // that takes: the scene is slower rather than anything left out of it. For
  // writing down what it does.
  void setTakesWholeSteps(const void *who, bool whole);
  bool takesWholeSteps() const;
  // The moment this step shows, for what moves by itself. ⚠️ Not the wall
  // clock: a step is drawn several times, for its views and its outputs, and
  // each must show the same moment. 0 in a scene nothing steps (a thumbnail).
  double contentTime() const;

  // A scene stepped by what arrives rather than by a clock: the live picture
  // it draws for (PhScene3d::plate), or a tracker's samples
  // (PhScene3d::stepDevice). Whether it has one, and the count that rises
  // with each arrival. Asked between steps.
  virtual bool hasStepSource() const { return false; }
  virtual uint64_t stepSourceCount() const { return 0; }

  // Pictures that leave the scene without a view onto it: what its cameras
  // draw into render textures, and the feeds other scenes ask of them
  // (PhCameraFeed). They draw once per runtime step -- the viewport, an output
  // and the runtime's own pass would otherwise each draw them again.
  // beginRenderEpoch() starts a step; claimOffscreenFrame() is true for the
  // first caller in it, which then draws them. A scene no runtime drives (a
  // preview, a test) never starts an epoch, and every caller draws.
  virtual void beginRenderEpoch() {}
  virtual bool claimOffscreenFrame() { return true; }
  // Whether there is anything of the kind at all.
  virtual bool hasOffscreenCameras() { return false; }
  // Whether a texture one draws into was rebuilt or never drawn, and so is
  // owed a frame by a scene that is holding still. Call under the GPU render
  // lock.
  virtual bool offscreenTargetsStale() { return false; }
  // The whole offscreen pass. Opens its own render passes.
  virtual void renderOffscreenCameras(PhGpuCommandBuffer & /*commandBuffer*/) {}
  // The cameras other scenes can ask a feed of, from the directory just built
  // of this scene (PhCameraFeed::publishCameras). Called on its runtime.
  virtual std::vector<PhCameraFeedSource>
  feedCameras(const PhSceneObjectDirectory &directory) const;

  // A pointer pressed on a picture of this scene (a camera of it on an output
  // window, its editor view): PhPointerRouter's, posted to this scene's
  // runtime. Default ignores it.
  virtual void pointer(const PhScenePointer & /*event*/) {}
  // Where a pointer on this scene's own pictures goes on (a composite's
  // canvases, to the cameras they show): published after every step, from the
  // scene's thread (PhPointerRoutes). Default has none.
  virtual void publishPointerRoutes() {}

  // The scene's contents to and from its file. Each scene type writes its own
  // archive; the base has none.
  virtual bool saveToFile(const std::string &path) const;
  // What saveToFile writes, before it is put in a format: what a scene is
  // compared by to tell whether it still holds what its file does. Null for a
  // scene type with no file.
  virtual PhArchive saveArchive() const;

  // Where a play session starts from, so stopping can put it back: the scene
  // as it was, with the live objects behind its references in `refs` (an
  // in-process round trip reconnects through them). None for a scene whose
  // play keeps what it changed -- a show goes on where it is.
  virtual std::optional<PhArchive> savePlayBaseline(
      std::unordered_map<std::string, PhVariant> & /*refs*/) const {
    return std::nullopt;
  }
  // Puts `baseline` back in place, keeping every object that is still there
  // (selection, references and editor state stay valid).
  virtual void restorePlayBaseline(
      const PhArchive & /*baseline*/,
      const std::unordered_map<std::string, PhVariant> & /*refs*/) {}
  virtual bool loadFromFile(const std::string &path);
  // Whether it is played at all: one open on a model (a Graph) is not -- what
  // plays the model makes an instance of its own -- and start() does nothing.
  virtual bool plays() const { return true; }
  // Open on an asset of another kind, one edited as this scene
  // (PhMeta::EditedIn): `resource` is its model, read instead of a file and
  // written back with saveToFile. False when this scene edits no such asset.
  virtual bool editResource(std::shared_ptr<PhResource> resource) {
    (void)resource;
    return false;
  }
  // The asset editResource took, or null: what to call the open document.
  virtual std::shared_ptr<PhResource> editedResource() const { return nullptr; }
  // What saveArchive() gives now that an edit may have changed it: checked a
  // moment after edits, on the scene's thread.
  virtual void formChanged(const PhArchive &form) { (void)form; }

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

  // What the scene draws its pictures in (PhSceneColorMode). New scenes take
  // the project's PhSceneSettings::defaultColorMode; a loaded one keeps its
  // own. Takes effect from the next frame drawn.
  PhSceneColorMode colorMode() const;
  void setColorMode(PhSceneColorMode mode);

  // Whether each step waits, briefly, for the scenes whose pictures this one
  // shows (a 3D camera on a 2D layer, a render texture another scene draws) to
  // finish their step of the same moment. On by default: two scenes at one
  // rate then move in step, rather than drifting into a frame shown twice and
  // the next one skipped. Off takes whatever they last drew -- for a source
  // that must never hold this scene back. See PhSceneBoard.
  bool waitForSources() const;
  void setWaitForSources(bool wait);
  // Whether a scene going out to a display -- or drawing for one that does --
  // times its steps by that display's refresh rather than by its own clock,
  // when the two rates agree (60 to 59.94 counts). On by default: two clocks
  // at one rate drift through each other, and every time the frames cross the
  // display's refresh one is shown twice and the next not at all. Off keeps
  // the scene's own clock. See PhDisplayClock.
  bool followDisplay() const;
  void setFollowDisplay(bool follow);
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
  // The objects whose expressions the scene works out; not those of something
  // on it that does so itself.
  virtual std::vector<PhObject *> expressionObjects() const;
  // What a step does with the tree under rootSceneNode().
  const PhTreePasses &treePasses() const;

  void setSceneState(SceneState state);
};
