#include "scene/composite/components/PhVectorShapeMaterial2d.hpp"

#include "render/PhGradientBlock2d.hpp"

#include <cstring>

namespace {
struct MaskFragUniform {
  float tint[4];
  float params[4]; // x: fade gamma, y: distance field available
};
static_assert(sizeof(MaskFragUniform) == 32);

PhColor times(const PhColor &color, const PhColor &tint, float opacity) {
  return PhColor(color.r * tint.r, color.g * tint.g, color.b * tint.b,
                 color.a * tint.a * opacity);
}
} // namespace

PhVectorPaint PhVectorShapeMaterial2d::tinted(const PhColor &tint) const {
  PhVectorPaint result = paint;
  result.color = times(fillColor, tint, opacity);
  for (auto &stop : result.stops)
    stop.color = times(stop.color, tint, opacity);
  return result;
}

PhByteArray
PhVectorShapeMaterial2d::fragmentUniform(float layerOpacity, bool hasTexture,
                                         const PhColor &tint) const {
  if (hasGradient()) {
    PhGradientBlock2d block;
    block.setPaint(tinted(tint));
    block.setPlaces(PhVectorTransforms::joined(toShape, paint.toGradient));
    block.focal[3] = layerOpacity;
    block.rowX[3] = fadeGamma;
    return PhByteArray(reinterpret_cast<const uint8_t *>(&block),
                       sizeof(block));
  }
  const PhColor color = times(fillColor, tint, opacity);
  MaskFragUniform frag{};
  frag.tint[0] = color.r;
  frag.tint[1] = color.g;
  frag.tint[2] = color.b;
  frag.tint[3] = color.a * layerOpacity;
  frag.params[0] = fadeGamma;
  frag.params[1] = hasTexture ? 1.0f : 0.0f;
  return PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag));
}
