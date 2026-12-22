#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhPostEffects.hpp"
#include "render/PhToneMapping.hpp"

#include <cstdint>
#include <memory>

class PhGpuCommandBuffer;

// Screen-space passes between the scene's HDR colour and the display image:
// exposure and tone mapping, then FXAA over the result. The effects a scene
// asks for (PhPostEffects) go where each is right: bloom is light, so it is
// added before the tone curve; a grade is of the picture seen, so after it; and
// what a lens and film leave comes after FXAA, which would smooth the grain
// away. With any of them an 8-bit picture is dithered, or a glow would show
// bands.
//
// The chain exists so tone mapping happens once. A lit material tone mapping
// its own output caps every surface at one independently -- a highlight
// cannot be brighter than a wall, and two materials cannot be compared.
//
class PH_API PhPostProcessChain {
public:
  PhPostProcessChain();
  ~PhPostProcessChain();

  PhPostProcessChain(const PhPostProcessChain &) = delete;
  PhPostProcessChain &operator=(const PhPostProcessChain &) = delete;

  // Format of the `ldrTarget` render() writes. The pipelines are built for it
  // and the intermediate matches it, so a deeper target keeps its precision
  // through FXAA. Safe to call every frame with an unchanged format; a change
  // drops the pipelines and the intermediate, so setSize() must follow.
  void setFormat(PhGpuTextureFormat format);
  PhGpuTextureFormat format() const;

  // (Re)create the intermediate targets. Safe to call every frame with an
  // unchanged size.
  void setSize(int width, int height);
  int width() const;
  int height() const;
  bool isReady() const;

  void setToneMapping(PhToneMapping mode);
  PhToneMapping toneMapping() const;
  // Linear multiplier applied before tone mapping.
  void setExposure(float exposure);
  float exposure() const;
  void setFxaaEnabled(bool enabled);
  bool fxaaEnabled() const;
  // Eye-dome lighting: shading from the depth alone, which is what shows a
  // point cloud's shape (it has no normals to light). 0 is off. Needs the
  // depth handed to render().
  void setEyeDome(float strength, float radiusPixels);
  float eyeDomeStrength() const;
  // Replaces what was set before; none by default. Without any the picture is
  // the same, bit for bit, as one that never heard of them.
  void setEffects(PhPostEffects effects);
  const PhPostEffects &effects() const;
  // Whether the picture's left edge goes on from its right one (a full
  // panorama), so that light spills across the seam.
  void setWraps(bool wraps);

  // The scene's depth, for the passes that read it: the texture (Sampler
  // usage) and the projection it was drawn with.
  struct Depth {
    PhGpuTexture *texture = nullptr;
    PhMatrix4f projection = PhMatrix4f::Identity();
  };

  // Run the chain from `hdrSource` into `ldrTarget`. Opens its own render
  // passes, so call it outside one. `ldrTarget` is fully overwritten.
  bool render(PhGpuCommandBuffer &cb, PhGpuTexture &hdrSource,
              PhGpuTexture &ldrTarget, const Depth *depth = nullptr);

  // Colour format the scene must render into for this chain to have anything
  // to work with.
  static constexpr PhGpuTextureFormat HdrFormat = PhGpuTextureFormat::RGBA16F;

  void invalidate();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
