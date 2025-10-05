#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include <memory>

// Forward declaration
class PhGpuGraphics;

class PH_API PhGpuContext : public PhObject {
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGpuContext();
  ~PhGpuContext() override;

  PhGpuContext(const PhGpuContext &) = delete;
  PhGpuContext &operator=(const PhGpuContext &) = delete;
  PhGpuContext(PhGpuContext &&) noexcept;
  PhGpuContext &operator=(PhGpuContext &&) noexcept;

  // Generic context operations
  bool isValid() const;
  int width() const;
  int height() const;

  // Internal handle (opaque pointer)
  void *getNativeHandle() const;
  void setNativeHandle(void *handle);

  // Set dimensions
  void setDimensions(int width, int height);

private:
  friend class PhGpuGraphics;
};
