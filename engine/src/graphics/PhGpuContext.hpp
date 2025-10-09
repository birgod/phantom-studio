#pragma once

#include "PhApi.hpp"
#include "PhGpuHandle.hpp"
#include "PhObject.hpp"
#include <memory>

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

  bool isValid() const;
  bool isReady() const;
  void waitUntilReady();

  void *getNativeHandle() const;
  PhGpuHandle getHandle() const;

  static PhGpuContext *getMain();
};
