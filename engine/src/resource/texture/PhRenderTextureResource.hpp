#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhTextureResource.hpp"
#include <memory>

/**
 * @brief GPU render target texture usable as a camera target
 *
 * Like Unity's RenderTexture / UE's Render Target. The color target lives in
 * the PhTextureResource base (ColorTarget|Sampler) so it can be sampled by
 * materials and sprites. A camera with this assigned as its targetTexture
 * renders into it each frame.
 */
class PH_API PhRenderTextureResource : public PhTextureResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRenderTextureResource();
  ~PhRenderTextureResource() override;

  PhRenderTextureResource(const PhRenderTextureResource &) = delete;
  PhRenderTextureResource &operator=(const PhRenderTextureResource &) = delete;
  PhRenderTextureResource(PhRenderTextureResource &&) = delete;
  PhRenderTextureResource &operator=(PhRenderTextureResource &&) = delete;

  void setWidth(int width);
  int getWidth() const;

  void setHeight(int height);
  int getHeight() const;

  void setSize(int width, int height);

  void setClearColor(const PhColor &color);
  PhColor getClearColor() const;

  // Color target == base getGpuTexture(); depth target is owned here.
  PhGpuTexture *getColorTarget() const;
  PhGpuTexture *getDepthTarget() const;

  // MSAA target rendered into, then resolved to the color target.
  // Null when MSAA is unsupported; render directly to the color target.
  PhGpuTexture *getMsaaColorTarget() const;

  bool isSelfEnabled() const override;
  void prepareGpuResources() override;

  // Live preview / CPU consumers: read the color target back to an RGBA8 CPU
  // image (synchronous GPU download, serialized with scene rendering). Null
  // until the target exists. Whatever a camera last rendered into it.
  std::shared_ptr<PhImage> acquireImage() const override;

protected:
  void onEnable() override;
};
