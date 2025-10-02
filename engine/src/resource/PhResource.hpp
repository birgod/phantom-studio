#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include <memory>

class PH_API PhResource : public PhObject {
public:
  enum class UpdatePolicy {
    Static = 0,
    OnDemand = 1,
    PerFrame = 2,
    Streamed = 3
  };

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
  virtual void start();
  virtual void stop();
  virtual void enabled();
  virtual void disabled();
  virtual void update(double deltaTime);

  // State management
  bool isStarted() const;
  bool isEnabled() const;
  void setEnabled(bool enabled);

  // Resource metadata
  size_t getSize() const;
  void setSize(size_t size);

  // Versioning & dirty tracking
  uint64_t getVersion() const;
  void incrementVersion();

  void markDirty();
  bool isDirty() const;
  void clearDirty();

  // Update policy
  void setUpdatePolicy(UpdatePolicy policy);
  UpdatePolicy getUpdatePolicy() const;
  bool needsUpdate() const;

protected:
  void setStarted(bool started);
};
