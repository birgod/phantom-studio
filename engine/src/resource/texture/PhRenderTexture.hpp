#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhTexture.hpp"
#include <memory>

/**
 * @brief GPU render target texture usable as a camera target
 *
 * Like Unity's RenderTexture / UE's Render Target. The color target lives in
 * the PhTexture base (ColorTarget|Sampler) so it can be sampled by materials
 * and sprites. A camera with this assigned as its targetTexture renders into
 * it each frame.
 */
class PH_API PhRenderTexture : public PhTexture {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRenderTexture();
  ~PhRenderTexture() override;

  PhRenderTexture(const PhRenderTexture &) = delete;
  PhRenderTexture &operator=(const PhRenderTexture &) = delete;
  PhRenderTexture(PhRenderTexture &&) = delete;
  PhRenderTexture &operator=(PhRenderTexture &&) = delete;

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

  bool shouldAutoEnable() const override;
  void prepareGpuResources() override;

protected:
  void onEnable() override;
};
