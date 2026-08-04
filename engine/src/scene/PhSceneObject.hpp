#pragma once

#include "PhEvent.hpp"
#include "PhObject.hpp"
#include <cstdint>
#include <memory>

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

  bool isLoaded() const;
  bool isStarted() const;

  virtual void load();
  virtual void unload();
  virtual void start();
  virtual void stop();
  virtual void update(double deltaTime);
  virtual void lateUpdate(double deltaTime);
  virtual bool onEvent(const PhEvent &event);

  // --- Extension points -----------------------------------------------------
  //
  // Public because a script overrides them, and reflection cannot register a
  // member it may not name. Calling one from outside is allowed but pointless:
  // the driver above (load / start / update) is what an owner uses.
  virtual void onLoad();
  virtual void onUnload();
  virtual void onStart();
  virtual void onStop();
  virtual void onUpdate(double deltaTime);

protected:
  virtual void onEnable();
  virtual void onDisable();
  virtual void onLateUpdate(double deltaTime);

  void setStarted(bool started);
};
