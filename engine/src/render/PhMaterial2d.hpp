#pragma once

#include "core/PhByteArray.hpp"
#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"

#include <optional>
#include <vector>

class PhGpuSampler;
class PhGpuTexture;
class PhTextureResource;

// How a drawn result combines with what is already on the surface.
//   Normal   alpha over
//   Additive light adds up, the way two projectors overlapping on a wall do
//   Multiply darkens what is under it -- how an edge-blend ramp is applied to
//            a finished image
//
// Lives here rather than on the renderer because both sides need the word: the
// renderer carries the authored choice, and a material may have no choice to
// offer.
enum class PhBlendMode2d { Normal, Additive, Multiply };

/**
 * @brief How to shade a 2D shape (shader + fragment uniform + sampler use)
 *
 * The "material" aspect of the source/renderer split. The vertex uniform is
 * always the mvp; this supplies the shader, whether it samples a texture, and
 * the per-draw fragment uniform. Concrete: PhSpriteMaterial2d (textured, tint),
 * PhVectorShapeMaterial2d (solid alpha shape). The renderer keys its pipeline
 * on shaderKey() × the shape's vertex layout.
 */
class PH_API PhMaterial2d {
public:
  virtual ~PhMaterial2d() = default;

  virtual const char *shaderKey() const = 0; // pipeline cache key
  virtual const char *vertShaderPath() const = 0;
  virtual const char *fragShaderPath() const = 0;
  virtual bool usesTexture() const = 0; // sampler count 1 vs 0

  // Whether what this draws is the picture the node's PhTextureProvider2d
  // offers. A source whose picture has not arrived (a movie not yet open, a
  // sprite with nothing assigned) is then left undrawn: nothing there is
  // transparent, not a white rectangle across the show.
  virtual bool showsSourceTexture() const { return false; }

  // Materials with generated lookup data may provide their own texture. When
  // null, the renderer uses the node's ordinary PhTextureProvider2d.
  virtual PhTextureResource *textureResource() const { return nullptr; }

  // A texture the shader reads beside the content. The material keeps it alive
  // while it is drawn.
  struct ExtraTexture {
    PhTextureResource *texture = nullptr;
    // Nothing is drawn until it is there: data colours are looked up in, say.
    // Another is white meanwhile, and the material's uniform says it is absent
    // if the shader has to know.
    bool required = false;
    // Instead of `texture`: one drawn for this very draw, and no asset.
    PhGpuTexture *drawn = nullptr;
    PhGpuSampler *drawnSampler = nullptr;
  };
  // Bound in this order at the sampler slots after the content's.
  //
  // ⚠️ The shader named by shaderKey() has to declare exactly as many. The
  // sampler count is part of the pipeline, so a material whose table comes and
  // goes names a different shader for each state rather than leaving a declared
  // sampler unbound.
  virtual std::vector<ExtraTexture> extraTextures() const { return {}; }

  // Fragment uniform bytes for this draw. `hasTexture` reflects whether a valid
  // texture is bound (textured materials gate sampling on it). `tint` is the
  // renderer's universal colour modulation, multiplied into the material's own
  // base colour so a renderer tint applies to any content (sprite / text / …).
  //
  // ⚠️ `opacity` goes into the alpha and nowhere else. The blend scales the
  // colour by the alpha, so an opacity in both is applied twice.
  virtual PhByteArray fragmentUniform(float opacity, bool hasTexture,
                                      const PhColor &tint) const = 0;

  // The blend this material only makes sense under, if it has one. Most have
  // none and the renderer's authored mode is used.
  //
  // ⚠️ Declared by the material rather than arranged by whoever adds it. Set on
  // the renderer from onStart, it never applies in a stopped editor and
  // depends on the renderer already existing. A ramp composited alpha-over is
  // an opaque white rectangle across the show, so this cannot be left to go
  // wrong.
  virtual std::optional<PhBlendMode2d> requiredBlendMode() const {
    return std::nullopt;
  }
};
