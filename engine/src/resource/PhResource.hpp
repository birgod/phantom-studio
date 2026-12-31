#pragma once

#include "core/PhSharedObject.hpp"
#include "core/PhSignal.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

// Whether the CPU-side data is there. One answer, from any thread.
enum class PhResourceStatus {
  Unloaded, // never loaded, or unloaded since
  Loading,  // onLoad is running (here or on a loading thread)
  Ready,    // loaded
  Failed,   // onLoad threw; loadError says why. load() tries again
};

// The status moved, or the resource was rebuilt from its definition (a reload,
// an edit): what a thumbnail, a panel or a script follows.
struct PhResourceChangedEvent {
  PhResourceStatus status = PhResourceStatus::Unloaded;
  uint64_t version = 0;
};

// A resource has three nested residency layers:
//
//   alive   - the object exists (shared_ptr / ResourceServer cache).
//   loaded  - CPU-side data is resident (file decoded, face opened); the heavy
//             IO/decode work lives in onLoad and is background-friendly.
//   online  - GPU/active residency, reference counted; the last release frees
//             it (onDisable). Enabling implies loading. Each use is one
//             (PhLease): a reference property's while its owner is active
//             (PhObjectLeases), a player's while it plays. A self-enabled
//             resource stays online for its whole life.
class PH_API PhResource : public PhSharedObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhResource();
  ~PhResource() override;

  PhResource(const PhResource &) = delete;
  PhResource &operator=(const PhResource &) = delete;

  void beginUse() override { enable(); }
  void endUse() override { disable(); }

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

  // Loaded layer: CPU data residency, on this thread. Idempotent; when a
  // loading thread is already at it, waits for that instead of loading twice.
  // Rethrows what onLoad threw (the status is then Failed).
  void load();
  // The same on a loading thread of the resource server, returning at once
  // (loaded here when there is no server). Needs an id the server knows.
  void requestLoad();
  // Until loaded or failed, at most `timeout`. True when loaded.
  bool waitLoaded(std::chrono::milliseconds timeout) const;
  // For whoever moves the file it reads: until resumeLoads(), on the same
  // thread, a load any other thread asks for waits instead of looking for the
  // file where it no longer is. (Half a minute at the most: nobody waits for
  // ever.) One that runs already is waited for, at most `timeout`; false when
  // it still runs then.
  bool pauseLoads(std::chrono::milliseconds timeout);
  void resumeLoads();
  void unload();
  PhResourceStatus loadStatus() const;
  bool isLoaded() const; // Ready
  // Why the last load failed; empty unless Failed.
  std::string loadError() const;
  PhSignal<PhResourceChangedEvent> &changed();

  // Refresh CPU residency in place (re-read the source), preserving
  // whoever holds it online, then bump version and mark dirty so dependent GPU
  // handles re-prepare lazily. No-op when not loaded.
  void reload();
  // A property was edited -- by a person or a script: the users follow (the
  // version), and the resource rebuilds what the edit made stale (onEdited).
  // ⚠️ Not reload(): that re-reads the source, which here would be slow and
  // would throw an edit to a source-backed value (a text's text) away.
  // No-op when not loaded.
  void edited();
  // How many of either have been done so far, of any resource: a scene that
  // stands still is drawn again when there was one.
  static uint64_t rebuildCount();

  // Online layer: GPU/active residency, reference counted. enable() loads first
  // if needed; the first enable runs onEnable, the last disable runs onDisable.
  void enable();
  void disable();
  bool isEnabled() const;
  int enableCount() const;

  // Whether loading this one is heavy enough to keep off the thread that asks
  // (a decode): then whoever uses it does not wait -- enable(), an asset
  // opening it, a reload and an edit all hand the work to a loading thread,
  // and a draw shows what is there until it is done. Default false.
  virtual bool loadsInBackground() const { return false; }

  // Whether what it holds depends on who manages colour (phColorManagement) and
  // how. When that changes, it is told as of an edit: onEdited. Default false.
  virtual bool usesColorManagement() const { return false; }

  // When true the resource keeps itself online for its whole lifetime,
  // independent of any holder (e.g. render targets, capture streams). Default
  // false: online residency is driven by active holders.
  virtual bool isSelfEnabled() const;

  // What the content (decoded pixels, samples, points) takes in memory now:
  // what letting it go would give back. 0 for a type that does not say.
  virtual size_t contentBytes() const { return 0; }
  // Whether the content can be let go and read again just as it is: all of it
  // came from its source, and nothing has been made or changed in memory since
  // (a picture painted in code, a text typed into). Default false.
  virtual bool canReleaseContent() const { return false; }
  // Let the content go (unload) when nothing holds it online and it can be
  // read again: one step with enable(), so a use begun meanwhile reads it
  // again rather than finding it gone. True when it was let go.
  bool releaseIfUnused();
  // When it was last in use: loaded, or let go by its last holder.
  std::chrono::steady_clock::time_point lastUsed() const;

  // Versioning & dirty tracking
  uint64_t version() const;
  void incrementVersion();

  void markDirty();
  bool isDirty() const;
  void clearDirty();

private:
  // reload() (`reread`) and edited(): here, or on a loading thread for a type
  // that loads there.
  void rebuild(bool reread);
  void rebuildHere(bool reread);

protected:
  // What an edit began is done only now, by itself (a shader is built): counted
  // as one more in rebuildCount().
  static void countRebuild();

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

  void onScriptGiven() override;
};
