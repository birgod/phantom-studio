#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include <memory>
#include <string>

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
  virtual void enabled();
  virtual void disabled();

  // Source path (virtual path e.g. "res://textures/ground.png", set on load)
  std::string getPath() const;
  void setPath(std::string path);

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
