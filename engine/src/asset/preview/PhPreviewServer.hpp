#pragma once

#include <core/PhSubsystem.hpp>
#include <reflection/PhApi.hpp>

#include <functional>
#include <memory>
#include <string>
#include <unordered_set>

class PhImage;
class PhPreviewProvider;
struct PhAsset;

// Lazily generates and caches small PNG previews of assets under
// cache://thumbnails/v1/{assetId}_{size}.png. Generation runs on a worker
// thread; a cached file is fresh while it is newer than the asset's source
// file. Headless-safe: CPU only, no editor dependency.
class PH_API PhPreviewServer : public PhSubsystem {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // Fired on the worker thread with the written PNG path (empty on failure).
  // Callbacks queued at finalize() are dropped.
  using Callback = std::function<void(const std::string &path)>;

  PhPreviewServer();
  ~PhPreviewServer() override;

  bool initialize() override;
  void finalize() override;

  // Engine update pump: runs at most one queued main-thread job (providers
  // whose needsMainThread() is true, e.g. GPU renders of shared resources).
  void update();

  // Bind a provider to a reflected type. Resolution walks the asset type's
  // base-class chain and takes the nearest binding, so binding a base type
  // covers its subclasses and a plugin binding its own type always wins.
  void registerProvider(const std::string &typeName,
                        std::shared_ptr<PhPreviewProvider> provider);

  // Provider for container subresources, dispatched on the composite asset id
  // ("<containerId>#<localId>") instead of a type.
  void registerSubResourceProvider(std::shared_ptr<PhPreviewProvider> provider);

  bool supports(const PhAsset &asset) const;

  // Viewer the editor should show for this asset. Resolution is layered: the
  // bound provider's surface(), else the type's type_meta("assetPreview") --
  // so a type needing only a viewer declares one line and no C++ -- else the
  // static image viewer.
  std::string previewSurfaceFor(const PhAsset &asset) const;

  // Fresh cached PNG path for the asset, or empty. Any thread, never blocks.
  std::string cachedPath(const PhAsset &asset, int size) const;

  // cachedPath when fresh; otherwise queues generation (coalescing duplicate
  // pending requests) and returns empty. onReady fires once the file is
  // written.
  std::string requestThumbnail(const PhAsset &asset, int size,
                               Callback onReady = {});

  // Synchronous generation: returns the cached path when fresh, otherwise runs
  // the matching provider inline (no queue) and writes the cache. The provider
  // executes on the calling thread, so the caller must run on a thread where
  // the provider's work is safe (e.g. the marshaled GUI/runtime thread for GPU
  // providers). Empty on failure. Used by request/response tools.
  std::string generateThumbnail(const PhAsset &asset, int size);

  // The preview itself, generated on the calling thread as generateThumbnail.
  // `asset` is an id or a project path, optionally "#<sub>" for a container's
  // sub-resource. Throws when there is no such asset or no preview for it.
  std::shared_ptr<PhImage> thumbnail(const std::string &asset, int size = 256);

  // Drop cached thumbnails of this asset (all sizes).
  void invalidate(const std::string &assetId);

  // Remove cache files not referenced by any current asset. A cache file is
  // kept when its base asset id (the part before any '#', so a container's
  // subresource thumbnails follow their owner) is in `validAssetIds`.
  // Returns the number of files removed.
  int sweepCache(const std::unordered_set<std::string> &validAssetIds);

  // Write `image` straight into the cache as the asset's thumbnail (fitted +
  // PNG-encoded). Lets live previews snapshot streaming content (webcam,
  // render targets) that offline providers cannot generate.
  bool storeThumbnail(const PhAsset &asset, int size,
                      std::shared_ptr<const PhImage> image);
};
