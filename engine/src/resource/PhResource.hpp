#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include <memory>
#include <string>

enum class ResourceState { Pending, Loading, Ready, Failed };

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

  // Lifecycle
  void load();
  void unload();
  bool isLoaded() const;

  // Associate this resource with an on-disk source. Types that back an asset
  // override this; the AssetServer calls it generically (no per-type code).
  // Default: not source-backed.
  virtual bool loadSource(const std::string &path);

  // When true the resource keeps itself online (enabled) for its whole
  // lifetime, independent of any holder (e.g. render targets, capture streams).
  // Default false: enable is driven by active holders (scene nodes, materials).
  virtual bool shouldAutoEnable() const;
  void enabled();
  void disabled();
  bool isEnabled() const;
  int getEnableCount() const;

  // Override to defer GPU/main-thread work after background load
  virtual bool needsMainThreadFinalize() const;
  virtual void finalizeOnMainThread();

  // Load state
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
};
