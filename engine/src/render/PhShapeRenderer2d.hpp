#pragma once

#include "core/PhColor.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhRect.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMaterial2d.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

class PhGpuCommandBuffer;
class PhGpuSampler;
class PhGpuUploads;
class PhShape2d;
enum class PhVertexLayout2d;

// The colour block every 2D material shader reads at fragment uniform slot 1
// (shader/color2d.hlsli): whether the texture it samples holds linear light,
// and whether the target takes it (phHoldsLinearLight of each's format), and
// whether the draw multiplies what is under it (PhBlendMode2d::Multiply), and
// whether the texture is premultiplied (PhTextureResource::isPremultiplied).
// And from where to where its texels are taken, for a draw of a part of it.
// PhShapeRenderer2d pushes it for every draw; anything else drawing with one
// of those shaders (sprite.frag, say) pushes it itself.
struct PhColorBlock2d {
  int32_t colorSpaces[4];
  // The least and the most u and v; none where all is 0.
  float part[4] = {};

  // Has only `source` of the texture shine in: up to the middles of its
  // outermost texels, which a filter does not go beyond. All of it: no bounds,
  // so that a texture that repeats still does.
  PH_API void showPart(const PhRectf &source, const PhGpuTexture &texture);
};
static_assert(sizeof(PhColorBlock2d) == 32);

inline PhColorBlock2d phColorBlock2d(bool sourceLinear, bool targetLinear,
                                     bool multiplies = false,
                                     bool premultiplied = false) {
  return {{sourceLinear ? 1 : 0, targetLinear ? 1 : 0, multiplies ? 1 : 0,
           premultiplied ? 1 : 0},
          {}};
}

// One 2D draw, said in full: no node, no siblings to ask. Whoever owns the
// thing being drawn gathers this -- a layer from its components, a sprite from
// itself -- and the renderer only draws it.
struct PhShapeDraw2d {
  const PhShape2d *shape = nullptr;
  const PhMaterial2d *material = nullptr;
  PhMatrix4f mvp = PhMatrix4f::Identity();

  // The picture a textured material samples. Without one the material gets a
  // white texel, so a tint alone still draws.
  PhGpuTexture *texture = nullptr;
  PhGpuSampler *sampler = nullptr;
  bool premultiplied = false; // PhTextureResource::isPremultiplied
  // Applied to a PosUV shape's UVs: flipped first, then squeezed into `source`
  // (a crop names part of the picture, and a flip mirrors that part). What is
  // next to the part does not shine in at its edges.
  bool flipHorizontal = false;
  bool flipVertical = false;
  PhRectf source{0.0f, 0.0f, 1.0f, 1.0f};

  // The authored blend. A material that only works one way overrides it
  // (PhMaterial2d::requiredBlendMode).
  PhBlendMode2d blend = PhBlendMode2d::Normal;
  PhColor tint{1.0f, 1.0f, 1.0f, 1.0f};
  float opacity = 1.0f;
  // Where its triangles lie over one another only the first of them is drawn,
  // so that nothing is twice there that can be seen through. It takes a stencil
  // of nothing in the pass; where that has none all are drawn.
  bool once = false;

  // The pass being drawn into. No sample count is the GPU server's MSAA. A
  // float target takes linear light, and the draw converts to it.
  PhGpuTextureFormat colorFormat = PhGpuTextureFormat::RGBA8;
  std::optional<PhGpuSampleCount> sampleCount;
};

/**
 * @brief Draws 2D shapes with 2D materials inside an open render pass
 *
 * The pass may have a stencil, which is afterwards as it was.
 *
 * Pipelines -- one per (shader × vertex layout × blend × target) -- are shared
 * by every drawer in the process. The geometry of the last shape drawn is this
 * drawer's own: one per drawer, since two sharing one would re-upload each
 * other's shapes every frame.
 */
class PH_API PhShapeRenderer2d {
public:
  PhShapeRenderer2d();
  ~PhShapeRenderer2d();

  PhShapeRenderer2d(const PhShapeRenderer2d &) = delete;
  PhShapeRenderer2d &operator=(const PhShapeRenderer2d &) = delete;

  // False when nothing was drawn: no device, an empty shape, a pipeline that
  // would not build, or a lookup table the material needs not uploaded yet.
  bool draw(PhGpuCommandBuffer &cb, const PhShapeDraw2d &draw);

  // Has the geometry of `draw` sent with that of others, ahead of the pass it
  // is drawn in. draw() sends what was not, by itself.
  void upload(PhGpuUploads &uploads, const PhShapeDraw2d &draw);
  // Whether that of `shape`, as it is now, was the last to be sent.
  bool has(const PhShape2d &shape) const;
  // PhShape2d::bounds(), known of the last one that was sent.
  PhRectf boundsOf(const PhShape2d &shape) const;

  // Drops this drawer's GPU objects (its geometry, the white texel).
  void release();

  // Makes the pipeline a draw with `material` would make when it comes first,
  // which stalls the frame it is in: for a shader made while the program runs.
  // Any thread, and takes no GPU lock, so frames go on meanwhile. The rest is
  // as PhShapeDraw2d says it; with no sample count, that among paths too
  // (PhVectorRenderer2d::begin). False when there is none to be made.
  static bool prepare(const PhMaterial2d &material, PhVertexLayout2d layout,
                      PhBlendMode2d blend, PhGpuTextureFormat colorFormat,
                      std::optional<PhGpuSampleCount> sampleCount = {});

  // Lets go of everything made of the shader `shaderKey`
  // (PhMaterial2d::shaderKey), for one that is replaced while the program runs:
  // the built-in ones are few and stay. What still draws with it makes its own
  // again. Any thread.
  static void dropShader(const std::string &shaderKey);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
