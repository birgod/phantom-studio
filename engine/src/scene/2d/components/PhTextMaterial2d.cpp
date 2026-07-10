#include "PhTextMaterial2d.hpp"
#include <cstring>

namespace {
struct TextFragUniform {
  float tint[4];
};
} // namespace

PhByteArray PhTextMaterial2d::fragmentUniform(float opacity,
                                              bool /*hasTexture*/) const {
  TextFragUniform frag{};
  frag.tint[0] = color.r;
  frag.tint[1] = color.g;
  frag.tint[2] = color.b;
  frag.tint[3] = color.a * opacity;
  return PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag));
}
