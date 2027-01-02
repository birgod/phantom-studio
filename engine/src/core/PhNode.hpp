#pragma once

#include "core/PhObject.hpp"

#include <cstdint>
#include <memory>
#include <string_view>
#include <type_traits>

// What a host plays: loaded, started, stepped, stopped and unloaded by whoever
// holds it, which may be switched off and locked against edits. A node of a
// scene's tree (PhSceneNode), one of a graph (PhGraphNode), and what is put on
// a scene node (PhComponent) are all one.
class PH_API PhNode : public PhObject {
private:
  // Runs the scripts of this object and of what would start with it.
  void startScripts();
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhNode();
  ~PhNode() override;

  PhNode(const PhNode &) = delete;
  PhNode &operator=(const PhNode &) = delete;

  bool isEnabled() const;
  void setEnabled(bool enabled);

  // Edit lock. When locked the object rejects editor-driven mutations
  // (property edits, structural changes) but keeps running: runtime/update
  // driven changes are not affected. Persisted state.
  bool isLocked() const;
  void setLocked(bool locked);
  // Effective lock: true when this object or an ancestor (node parent chain /
  // owning node) is locked.
  virtual bool isLockedInHierarchy() const;
  // Whether an edit from the editor -- the panel, a gizmo, an AI tool -- may
  // not change `name` now. The object's lock covers everything but itself; a
  // node's transform lock covers its transform. The one question every edit
  // path asks, so a lock has one meaning wherever an edit comes from.
  virtual bool isPropertyLocked(std::string_view name) const;

  bool isLoaded() const;
  bool isStarted() const;

  // --- Lifecycle ------------------------------------------------------------
  //
  // The scene drives these and an object answers in onLoad(), onStart() and
  // the rest. Not virtual: an object names what it drives along with itself
  // in drivenCount() / drivenAt(), and the order, the guards and the hooks
  // stay here, the same for every kind (an override that forgets to call
  // through silences every hook below it). Named for the scene so the plain
  // verbs stay free for what an object does of its own (a player's stop(), a
  // recorder's start()).
  //
  // Load and start reach the object, then what it drives; stop and unload go
  // the other way round. What it drives starts only while the object runs
  // (enabled, and isTakingPart()), and starts as soon as it comes to run.
  //
  // Every script of what starts together is running before the first of them
  // hears onStart: one may reach for another there, whatever their order.
  void loadNode();
  void unloadNode();
  void startNode();
  void stopNode();
  // Only while running and started.
  void updateNode(double deltaTime);
  // Make this object's content current for the step. Content that arrives on
  // its own -- a video, a camera, a stream, a capture card -- keeps arriving
  // whether or not the scene is playing and whether or not anyone is looking,
  // so this runs every step while running and loaded, unlike updateNode().
  //
  // The other half of the pair is hasLiveContent().
  //
  // ⚠️ Taking a frame belongs here and **not in render**: a scene is drawn once
  // per view (a 3D panel has a main view and a camera preview), and a source
  // with a playhead advances every time it is asked, so taking frames while
  // drawing consumes one per view and shows one of them.
  void updateNodeContent();
  // Whether anything updateNodeContent() reaches has live content: the
  // same walk, so what says it is live is what gets updated.
  bool nodeHasLiveContent() const;

  // What a pass over all there are asks of each. False only when the answer to
  // it is known to be nothing: the class has no override of it and no script
  // may have one. In a scene of thousands that is nearly all of them, and
  // PhTreePasses goes by the others alone.
  // The last four are a PhComponent3d's, and the last two a PhComponent2d's as
  // well; no script has a say in what is drawn.
  enum class Pass : uint8_t {
    Update,
    Content,
    LiveContent,
    PeelPose,
    LateContent,
    Draw, // a picture or a depth
    Gizmo
  };
  bool answersTo(Pass pass) const;
  // Whether this one has nothing to do in a pass all the same, as it is now: a
  // sprite that plays nothing. ⚠️ It says so when that is another
  // (onStateChanged), for it is not asked at every step; and as a class made
  // from its own may do more, it answers for its very class. One with a script
  // is never at rest. Only of those PhTreePasses makes.
  virtual bool isAtRest(Pass /*pass*/) const { return false; }
  // Said of each class as it is registered (PhType), so that none has to say
  // it of itself.
  template <typename T> static void noteKind(PhTypeInfo &type) {
    if constexpr (requires { &T::onUpdate; })
      if constexpr (std::is_same_v<decltype(&T::onUpdate),
                                   decltype(&PhNode::onUpdate)>)
        noteLeftAsIs(type, Pass::Update);
    if constexpr (requires { &T::onUpdateContent; })
      if constexpr (std::is_same_v<decltype(&T::onUpdateContent),
                                   decltype(&PhNode::onUpdateContent)>)
        noteLeftAsIs(type, Pass::Content);
    if constexpr (requires { &T::hasLiveContent; })
      if constexpr (std::is_same_v<decltype(&T::hasLiveContent),
                                   decltype(&PhNode::hasLiveContent)>)
        noteLeftAsIs(type, Pass::LiveContent);
  }

  // --- Extension points -----------------------------------------------------
  //
  // Public because a script overrides them, and reflection cannot register a
  // member it may not name. Calling one from outside is allowed but pointless:
  // the driver above (loadNode / startNode / updateNode) is what an owner
  // uses.
  virtual void onLoad();
  virtual void onUnload();
  virtual void onStart();
  virtual void onStop();
  virtual void onUpdate(double deltaTime);
  virtual void onUpdateContent();
  // Whether this object's content changes on its own -- a video, a webcam, a
  // camera feed. A stopped scene renders on demand, so anything that streams
  // has to say so or its frames never reach the viewport.
  virtual bool hasLiveContent() const { return false; }

protected:
  virtual void onEnable();
  virtual void onDisable();
  // `enabled` changed, started or not. onEnable / onDisable are the playing
  // half; this is for what an object does in the editor too (content that
  // plays while stopped stops when its component is switched off).
  virtual void onEnabledChanged(bool /*enabled*/) {}
  // It was switched on or off, locked, loaded, started, or the other way: what
  // others under it, or whoever goes through all there are, depend on. Said
  // before anybody else is told, on whichever thread that was done.
  virtual void onStateChanged() {}

  // What this object drives along with itself, in the order it loads and
  // starts them: a node's components then its children, a group's inner
  // nodes. Asked by index on every pass, so the list may change between two.
  virtual size_t drivenCount() const { return 0; }
  virtual PhNode *drivenAt(size_t /*index*/) const { return nullptr; }
  // Whether what it drives starts, steps and stops with it, or it does that
  // itself when the time comes (a Task). Loaded with it either way.
  virtual bool playsDriven() const { return true; }
  // Whether it takes part in the scene now, beyond its own `enabled` (a node:
  // active in hierarchy). A kind whose answer changes calls drivenRuns() when
  // it starts to.
  virtual bool isTakingPart() const { return true; }
  // The same, where what drives it is known to: asked of each at every step.
  virtual bool isTakingPartHere() const { return isTakingPart(); }

  // Enabled and taking part: updated, its content kept current, and what it
  // drives started.
  bool isRunning() const;
  // Brings `driven`, newly under this object, level with it: loaded when this
  // is, started when this is started and running.
  void syncDriven(PhNode &driven) const;
  // Starts what it drives that has not started, now that it runs. A no-op
  // unless it is started and running.
  void drivenRuns();

  void onScriptGiven() override;

  static void noteLeftAsIs(PhTypeInfo &type, Pass pass);

private:
  bool isRunningHere() const { return isEnabled() && isTakingPartHere(); }
  // The passes over what runs, once this is known to.
  void updateRunning(double deltaTime);
  void updateRunningContent();
  bool isRunningContentLive() const;
};
