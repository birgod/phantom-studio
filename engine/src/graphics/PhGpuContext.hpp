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
  explicit PhGpuContext(int width, int height, bool offscreen = false);
  ~PhGpuContext() override;

  PhGpuContext(const PhGpuContext &) = delete;
  PhGpuContext &operator=(const PhGpuContext &) = delete;
  PhGpuContext(PhGpuContext &&) noexcept;
  PhGpuContext &operator=(PhGpuContext &&) noexcept;

  void create(int width, int height, bool offscreen = false);
  void destroy();

  bool isValid() const;
  bool isReady() const;
  void waitUntilReady();

  int width() const;
  int height() const;
  void *getNativeHandle() const;

  PhGpuHandle getHandle() const;

  static PhGpuContext *getMain();
};
