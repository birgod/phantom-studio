#include "render/PhColorAdjustMaterial2d.hpp"

#include "gpu/PhGpuTexture.hpp"
#include "resource/color/PhColorLutResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <cstring>

namespace {
// Mirrors MaterialBlock in sprite.frag.hlsl under PH_SPRITE_GRADE. The same
// block with or without a table, so the two shaders differ only in a sampler.
struct ColorAdjustFragUniform {
  float tint[4];
  int flags[4];     // flags[0]: hasTexture
  float rows[3][4]; // correction matrix: xyz coefficients, w offset
  float params[4];  // x: 1 / gamma, y: table amount
  float lutGrid[4]; // x: table size, y: tile columns, z: tile rows
};
static_assert(sizeof(ColorAdjustFragUniform) == 112);
} // namespace

bool PhColorAdjustMaterial2d::isIdentity() const {
  return adjust.isIdentity() && (lutAmount <= 0.0f || !lookupTexture());
}

PhTextureResource *PhColorAdjustMaterial2d::lookupTexture() const {
  if (!lut || lutAmount <= 0.0f || !lut->lut.isValid())
    return nullptr;
  // Only once it can actually be bound. Until then the answer is the shader
  // without a table, not a pipeline waiting on a texture.
  PhTextureResource *texture = lut->texture.get();
  PhGpuTexture *gpu = texture ? texture->gpuTexture() : nullptr;
  return gpu && gpu->isValid() ? texture : nullptr;
}

std::vector<PhMaterial2d::ExtraTexture>
PhColorAdjustMaterial2d::extraTextures() const {
  if (PhTextureResource *table = lookupTexture())
    return {{.texture = table, .required = true}};
  return {};
}

const char *PhColorAdjustMaterial2d::shaderKey() const {
  return lookupTexture() ? "spriteGradeLut" : "spriteGrade";
}

const char *PhColorAdjustMaterial2d::fragShaderPath() const {
  return lookupTexture() ? "exe://shader/sprite_grade_lut.frag.spv"
                         : "exe://shader/sprite_grade.frag.spv";
}

PhByteArray
PhColorAdjustMaterial2d::fragmentUniform(float opacity, bool hasTexture,
                                         const PhColor &tint) const {
  ColorAdjustFragUniform frag{};
  frag.tint[0] = tint.r;
  frag.tint[1] = tint.g;
  frag.tint[2] = tint.b;
  frag.tint[3] = tint.a * opacity;
  frag.flags[0] = hasTexture ? 1 : 0;

  const PhColorAdjust::Matrix matrix = adjust.matrix();
  std::memcpy(frag.rows, matrix.rows, sizeof(frag.rows));
  frag.params[0] = adjust.gammaExponent();
  frag.params[1] =
      lutAmount < 1.0f ? (lutAmount > 0.0f ? lutAmount : 0.0f) : 1.0f;
  if (lookupTexture()) {
    const PhColorLut::Layout grid = lut->lut.layout();
    frag.lutGrid[0] = static_cast<float>(grid.size);
    frag.lutGrid[1] = static_cast<float>(grid.columns);
    frag.lutGrid[2] = static_cast<float>(grid.rows);
  }
  return PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag));
}
