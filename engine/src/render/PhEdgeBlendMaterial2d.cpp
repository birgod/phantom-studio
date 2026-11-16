#include "render/PhEdgeBlendMaterial2d.hpp"

#include <cstring>

namespace {
struct EdgeBlendFragUniform {
  float tint[4];
  int flags[4]; // flags[0]: hasTexture
  float widths[4];
  float gammas[4];
};
static_assert(sizeof(EdgeBlendFragUniform) == 64);
} // namespace

PhByteArray PhEdgeBlendMaterial2d::fragmentUniform(float opacity,
                                                   bool hasTexture,
                                                   const PhColor &tint) const {
  EdgeBlendFragUniform frag{};
  frag.tint[0] = tint.r * opacity;
  frag.tint[1] = tint.g * opacity;
  frag.tint[2] = tint.b * opacity;
  frag.tint[3] = tint.a * opacity;
  frag.flags[0] = hasTexture ? 1 : 0;
  frag.widths[0] = blend.widthL;
  frag.widths[1] = blend.widthR;
  frag.widths[2] = blend.widthT;
  frag.widths[3] = blend.widthB;
  frag.gammas[0] = blend.gammaL;
  frag.gammas[1] = blend.gammaR;
  frag.gammas[2] = blend.gammaT;
  frag.gammas[3] = blend.gammaB;
  return PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag));
}
