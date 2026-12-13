#pragma once

#include "core/PhObject.hpp"
#include "event/PhEvent.hpp"

#include <cstdint>
#include <memory>
#include <string_view>

// Flags shared by 2D/3D components (mirrors PhNodeFlag for nodes).
// EditorOnly components (e.g. gizmos) are skipped by serialization and hidden
// from the inspector.
enum class PhComponentFlag : uint32_t {
  EditorOnly = 1u << 0,
};

class PH_API PhSceneObject : public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSceneObject();
  ~PhSceneObject() override;

  PhSceneObject(const PhSceneObject &) = delete;
  PhSceneObject &operator=(const PhSceneObject &) = delete;
  PhSceneObject(PhSceneObject &&) noexcept;
  PhSceneObject &operator=(PhSceneObject &&) noexcept;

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

  // The scene drives these; an object answers in onLoad(), onStart() and the
  // rest. Named for the scene so that the plain verbs stay free for what an
  // object does of its own (a player's stop(), a recorder's start()): taking
  // one of them would override the scene's call, and the scene would then
  // stop the playback and never the object.
  virtual void sceneLoad();
  virtual void sceneUnload();
  virtual void sceneStart();
  virtual void sceneStop();
  virtual void sceneUpdate(double deltaTime);
  virtual void sceneLateUpdate(double deltaTime);

  // Make this object's content current for the step. Content that arrives on
  // its own -- a video, a camera, a stream, a capture card -- keeps arriving
  // whether or not the scene is playing and whether or not anyone is looking,
  // so this runs every step while loaded, unlike sceneUpdate().
  //
  // The other half of the pair is hasLiveContent(), which says an object has
  // such content and so the viewport must keep redrawing.
  //
  // ⚠️ Taking a frame belongs here and **not in render**: a scene is drawn once
  // per view (a 3D panel has a main view and a camera preview), and a source
  // with a playhead advances every time it is asked, so taking frames while
  // drawing consumes one per view and shows one of them.
  virtual void updateContent();

  virtual bool onEvent(const PhEvent &event);

  // --- Extension points -----------------------------------------------------
  //
  // Public because a script overrides them, and reflection cannot register a
  // member it may not name. Calling one from outside is allowed but pointless:
  // the driver above (sceneLoad / sceneStart / sceneUpdate) is what an owner
  // uses.
  virtual void onLoad();
  virtual void onUnload();
  virtual void onStart();
  virtual void onStop();
  virtual void onUpdate(double deltaTime);
  virtual void onUpdateContent();

protected:
  virtual void onEnable();
  virtual void onDisable();
  // `enabled` changed, started or not. onEnable / onDisable are the playing
  // half; this is for what an object does in the editor too (content that
  // plays while stopped stops when its component is switched off).
  virtual void onEnabledChanged(bool /*enabled*/) {}
  virtual void onLateUpdate(double deltaTime);

  void setStarted(bool started);
};
