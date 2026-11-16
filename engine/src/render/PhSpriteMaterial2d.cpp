#include "render/PhSpriteMaterial2d.hpp"

#include <cstring>

namespace {
struct SpriteFragUniform {
  float tint[4];
  int flags[4]; // flags[0]: hasTexture
};
} // namespace

PhByteArray PhSpriteMaterial2d::fragmentUniform(float opacity, bool hasTexture,
                                                const PhColor &tint) const {
  SpriteFragUniform frag{};
  frag.tint[0] = tint.r * opacity;
  frag.tint[1] = tint.g * opacity;
  frag.tint[2] = tint.b * opacity;
  frag.tint[3] = tint.a * opacity;
  frag.flags[0] = hasTexture ? 1 : 0;
  return PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag));
}
