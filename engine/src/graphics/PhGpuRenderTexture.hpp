#pragma once

#include "PhApi.hpp"
#include "PhGpuHandle.hpp"
#include "PhGpuTexture2d.hpp"
#include "PhObject.hpp"
#include <memory>

// TODO: Reimplement with SDL_GPU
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

  PhGpuTexture2d *getDepthTexture();
  const PhGpuTexture2d *getDepthTexture() const;

  int width() const;
  int height() const;

  PhGpuHandle getFrameBufferHandle() const;
  bool isValid() const;
};
