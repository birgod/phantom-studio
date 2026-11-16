#include "render/PhColorAdjust.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>

namespace {

// Rec.709 luma: what "grey of the same brightness" means for encoded video.
constexpr float kLuma[3] = {0.2126f, 0.7152f, 0.0722f};

struct Affine {
  float m[3][4];

  static Affine identity() {
    return {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
  }

  // The transform that applies `this` first and `next` after it.
  Affine then(const Affine &next) const {
    Affine out{};
    for (int r = 0; r < 3; ++r) {
      for (int c = 0; c < 4; ++c) {
        float sum = c == 3 ? next.m[r][3] : 0.0f;
        for (int k = 0; k < 3; ++k)
          sum += next.m[r][k] * m[k][c];
        out.m[r][c] = sum;
      }
    }
    return out;
  }
};

} // namespace

bool PhColorAdjust::isIdentity() const {
  return brightness == 0.0f && contrast == 1.0f && saturation == 1.0f &&
         std::fmod(hue, 360.0f) == 0.0f && gamma == 1.0f && gain.r == 1.0f &&
         gain.g == 1.0f && gain.b == 1.0f;
}

float PhColorAdjust::gammaExponent() const {
  return 1.0f / std::max(gamma, 0.01f);
}

PhColorAdjust::Matrix PhColorAdjust::matrix() const {
  Affine total = Affine::identity();

  Affine step = Affine::identity();
  step.m[0][0] = gain.r;
  step.m[1][1] = gain.g;
  step.m[2][2] = gain.b;
  total = total.then(step);

  step = Affine::identity();
  for (int r = 0; r < 3; ++r)
    step.m[r][3] = brightness;
  total = total.then(step);

  // About mid grey, so turning contrast down heads for grey rather than black.
  step = Affine::identity();
  for (int r = 0; r < 3; ++r) {
    step.m[r][r] = contrast;
    step.m[r][3] = 0.5f * (1.0f - contrast);
  }
  total = total.then(step);

  // lerp(luma, colour, saturation).
  step = Affine::identity();
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c)
      step.m[r][c] =
          (1.0f - saturation) * kLuma[c] + (r == c ? saturation : 0.0f);
  total = total.then(step);

  // A rotation about (1, 1, 1): greys stay where they are, which is what makes
  // it a change of hue and nothing else.
  const float radians = hue * 3.14159265358979323846f / 180.0f;
  const float cosA = std::cos(radians);
  const float sinA = std::sin(radians);
  const float third = (1.0f - cosA) / 3.0f;
  const float root = sinA / std::sqrt(3.0f);
  step = Affine::identity();
  step.m[0][0] = step.m[1][1] = step.m[2][2] = cosA + third;
  step.m[0][1] = step.m[1][2] = step.m[2][0] = third - root;
  step.m[0][2] = step.m[1][0] = step.m[2][1] = third + root;
  total = total.then(step);

  Matrix out{};
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 4; ++c)
      out.rows[r][c] = total.m[r][c];
  return out;
}

PhColor PhColorAdjust::apply(const PhColor &color) const {
  const Matrix m = matrix();
  const float exponent = gammaExponent();
  const float in[3] = {color.r, color.g, color.b};
  float out[3];
  for (int r = 0; r < 3; ++r) {
    const float value = m.rows[r][0] * in[0] + m.rows[r][1] * in[1] +
                        m.rows[r][2] * in[2] + m.rows[r][3];
    out[r] = std::pow(std::clamp(value, 0.0f, 1.0f), exponent);
  }
  return PhColor(out[0], out[1], out[2], color.a);
}

PH_REGISTRATION {
  PhType<PhColorAdjust>("ColorAdjust")
      .module("Render")
      .constructor<>()
      .property("brightness", &PhColorAdjust::brightness)
      .property("contrast", &PhColorAdjust::contrast)
      .property("saturation", &PhColorAdjust::saturation)
      .property("hue", &PhColorAdjust::hue)
      .property("gamma", &PhColorAdjust::gamma)
      .property("gain", &PhColorAdjust::gain);
}
