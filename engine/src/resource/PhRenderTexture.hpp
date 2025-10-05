#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include "PhTexture2d.hpp"
#include <memory>

class PH_API PhRenderTexture : public PhResource {
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRenderTexture(int width, int height,
                  PhTexture::Format format = PhTexture::Format::RGBA8,
                  bool useDepth = true);
  ~PhRenderTexture() override;

  PhRenderTexture(PhRenderTexture &&) noexcept;
  PhRenderTexture &operator=(PhRenderTexture &&) noexcept;
  PhRenderTexture(const PhRenderTexture &) = delete;
  PhRenderTexture &operator=(const PhRenderTexture &) = delete;

  // Access
  PhTexture2d *getColorTexture();
  const PhTexture2d *getColorTexture() const;

  uint16_t getFrameBufferHandle() const;
  bool isValid() const;

  int width() const;
  int height() const;
  PhTexture::Format format() const;
};
