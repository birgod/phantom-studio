#include "render/PhPictureSample.hpp"

namespace {
std::optional<PhPictureSample> &held() {
  static std::optional<PhPictureSample> sample;
  return sample;
}
} // namespace

const std::optional<PhPictureSample> &PhPictureSample::current() {
  return held();
}

void PhPictureSample::set(const std::optional<PhPictureSample> &sample) {
  held() = sample;
}

PhVector2f PhPictureSample::offsetOf(uint32_t index, uint32_t count) {
  if (count < 2)
    return {0.0f, 0.0f};
  // Hammersley's points: a row each, and in it by the bits turned round.
  uint32_t bits = index;
  float across = 0.0f;
  for (float share = 0.5f; bits; bits >>= 1, share *= 0.5f)
    if (bits & 1)
      across += share;
  float width = 1.0f;
  while (width * static_cast<float>(count) > 1.0f)
    width *= 0.5f;
  return {across + 0.5f * width - 0.5f,
          (static_cast<float>(index) + 0.5f) / static_cast<float>(count) -
              0.5f};
}
