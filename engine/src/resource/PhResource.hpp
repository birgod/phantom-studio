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

  // Lifecycle hooks (override in derived classes)
  virtual bool shouldAutoEnable() const;
  virtual void enabled();
  virtual void disabled();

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
};
