#pragma once

#include "PhApi.hpp"
#include "PhGpuHandle.hpp"
#include "PhGpuTexture.hpp"
#include "PhGpuTexture2d.hpp"
#include "PhObject.hpp"
#include <memory>

class PhGpuGraphics;

class PH_API PhGpuRenderTexture : public PhObject {
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGpuRenderTexture();
  explicit PhGpuRenderTexture(
      int width, int height,
      PhGpuTexture::Format format = PhGpuTexture::Format::RGBA8,
      bool useDepth = true);
  ~PhGpuRenderTexture() override;

  PhGpuRenderTexture(PhGpuRenderTexture &&) noexcept;
  PhGpuRenderTexture &operator=(PhGpuRenderTexture &&) noexcept;
  PhGpuRenderTexture(const PhGpuRenderTexture &) = delete;
  PhGpuRenderTexture &operator=(const PhGpuRenderTexture &) = delete;

  void create(int width, int height,
              PhGpuTexture::Format format = PhGpuTexture::Format::RGBA8,
              bool useDepth = true);
  void destroy();

  PhGpuTexture2d *getColorTexture();
  const PhGpuTexture2d *getColorTexture() const;

  uint16_t getFrameBufferHandle() const;
  bool isValid() const;
  bool isReady() const;
  void waitUntilReady();

  int width() const;
  int height() const;
  PhGpuTexture::Format format() const;

  PhGpuHandle getHandle() const;
};
