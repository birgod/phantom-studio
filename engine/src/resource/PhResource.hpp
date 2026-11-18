#pragma once

#include "core/PhObject.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

enum class ResourceState { Pending, Loading, Ready, Failed };

// A resource has three nested residency layers:
//
//   alive   - the object exists (shared_ptr / ResourceServer cache).
//   loaded  - CPU-side data is resident (file decoded, face opened); the heavy
//             IO/decode work lives in onLoad and is background-friendly.
//   online  - GPU/active residency, reference counted; the last release frees
//             it (onDisable). Enabling implies loading. Driven by whoever
//             holds it in a reference property while active (PhResourceUses:
//             a loaded scene object, an enabled resource), except for
//             self-enabled resources which stay online for their whole life.
class PH_API PhResource : public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhResource();
  ~PhResource() override;

  PhResource(PhResource &&) noexcept;
  PhResource &operator=(PhResource &&) noexcept;
  PhResource(const PhResource &) = delete;
  PhResource &operator=(const PhResource &) = delete;

  // Shared by whoever uses it: a reference keeps it alive.
  bool isHeldByReferences() const override { return true; }

  // Associate this resource with an on-disk source. Types that back an asset
  // override this; the AssetServer calls it generically (no per-type code).
  // Default: not source-backed.
  virtual bool loadSource(const std::string &path);

  // The file this resource came from was renamed, and only its name changed.
  //
  // Separate from loadSource() because the bytes are the same file: re-reading
  // would throw away edits that have not been saved yet, and the resource has
  // to keep its identity so everything already pointing at it stays valid.
  // Types that remember where they were loaded from override this.
  virtual void sourceMoved(const std::string &newPath) { (void)newPath; }

  // Loaded layer: CPU data residency. Idempotent.
  void load();
  void unload();
  bool isLoaded() const;

  // Refresh CPU residency in place (re-read the source), preserving
  // online/enable claims, then bump version and mark dirty so dependent GPU
  // handles re-prepare lazily. No-op when not loaded.
  void reload();
  // A property was edited -- by a person or a script: the users follow (the
  // version), and the resource rebuilds what the edit made stale (onEdited).
  // ⚠️ Not reload(): that re-reads the source, which here would be slow and
  // would throw an edit to a source-backed value (a text's text) away.
  // No-op when not loaded.
  void edited();

  // Online layer: GPU/active residency, reference counted. enable() loads first
  // if needed; the first enable runs onEnable, the last disable runs onDisable.
  void enable();
  void disable();
  bool isEnabled() const;
  int getEnableCount() const;

  // When true the resource keeps itself online for its whole lifetime,
  // independent of any holder (e.g. render targets, capture streams). Default
  // false: online residency is driven by active holders.
  virtual bool isSelfEnabled() const;

  // Override to defer GPU/main-thread work after a background load.
  virtual bool needsMainThreadFinalize() const;
  virtual void finalizeOnMainThread();

  // Async readiness state.
  ResourceState getState() const;
  void setState(ResourceState state);
  bool isReady() const;
  bool hasFailed() const;

  // Resource metadata
  size_t getSize() const;
  void setSize(size_t size);

  // Versioning & dirty tracking
  uint64_t getVersion() const;
  void incrementVersion();

  void markDirty();
  bool isDirty() const;
  void clearDirty();

protected:
  virtual void onLoad();
  virtual void onUnload();
  virtual void onEnable();
  virtual void onDisable();

  // Re-acquire CPU data without dropping loaded/online residency. Default
  // re-runs the load hooks (onUnload then onLoad); types that re-decode from a
  // source override this.
  virtual void onReload();
  // After an edit (edited()). Default nothing: what reads a property reads it
  // live. A type whose source path can be edited reads the new file here.
  virtual void onEdited() {}
};
