#pragma once

#include "PhApi.hpp"
#include "PhGpuTexture.hpp"
#include <cstdint>
#include <memory>

class PhGpuCommandBuffer;

enum class PhToneMapping : int32_t {
  // Clamp to the display range. Exact passthrough for content that was authored
  // in display space (video surfaces, unlit colour swatches).
  None = 0,
  Reinhard = 1,
  // Filmic: rolls highlights towards white instead of desaturating them.
  ACES = 2,
};

// Screen-space passes between the scene's HDR colour and the display image:
// exposure and tone mapping, then FXAA over the result.
//
// The chain exists so tone mapping happens once. Each lit material used to
// Reinhard and gamma its own output, which capped every surface at one
// independently -- a highlight could not be brighter than a wall, and two
// materials could not be compared.
//
// Ping-pongs between two intermediate targets so a pass never samples the
// texture it is writing.
class PH_API PhPostProcessChain {
public:
  PhPostProcessChain();
  ~PhPostProcessChain();

  PhPostProcessChain(const PhPostProcessChain &) = delete;
  PhPostProcessChain &operator=(const PhPostProcessChain &) = delete;

  // (Re)create the intermediate targets. Safe to call every frame with an
  // unchanged size.
  void setSize(int width, int height);
  int width() const;
  int height() const;
  bool isReady() const;

  void setToneMapping(PhToneMapping mode);
  PhToneMapping getToneMapping() const;
  // Linear multiplier applied before tone mapping.
  void setExposure(float exposure);
  float getExposure() const;
  void setFxaaEnabled(bool enabled);
  bool getFxaaEnabled() const;

  // Run the chain from `hdrSource` into `ldrTarget`. Opens its own render
  // passes, so call it outside one. `ldrTarget` is fully overwritten.
  bool render(PhGpuCommandBuffer &cb, PhGpuTexture &hdrSource,
              PhGpuTexture &ldrTarget);

  // Colour format the scene must render into for this chain to have anything
  // to work with.
  static constexpr PhGpuTextureFormat HdrFormat = PhGpuTextureFormat::RGBA16F;

  void invalidate();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
