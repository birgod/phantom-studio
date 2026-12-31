#include "render/PhColorLook.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace {

using Matrix = Eigen::Matrix3f;
using Vector = Eigen::Vector3f;

constexpr float kGamma = 2.2f;
const Vector kLuma(0.2126f, 0.7152f, 0.0722f);

Matrix rows(std::array<float, 9> m) {
  Matrix out;
  out << m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8];
  return out;
}

Vector of(const PhColor &color) { return {color.r, color.g, color.b}; }

float smooth(float from, float to, float x) {
  const float t =
      std::clamp((x - from) / std::max(to - from, 1e-5f), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

// What takes white to be another, by von Kries in CIECAT16: the light it was
// seen in was that much bluer or warmer than D65.
Matrix balance(float temperature, float tint) {
  static const Matrix toXyz =
      rows({0.4124564f, 0.3575761f, 0.1804375f, 0.2126729f, 0.7151522f,
            0.0721750f, 0.0193339f, 0.1191920f, 0.9503041f});
  static const Matrix toCones =
      rows({0.401288f, 0.650173f, -0.051461f, -0.250268f, 1.204414f, 0.045854f,
            -0.002079f, 0.048952f, 0.953127f});
  static const Matrix cones = toCones * toXyz;
  const auto white = [](float x, float y) {
    return Vector(toCones * Vector(x / y, 1.0f, (1.0f - x - y) / y));
  };
  // Along the daylights, further to the one side than there are to the other.
  const float x =
      0.31271f - temperature * (temperature < 0.0f ? 0.0214f : 0.066f);
  const float y = 2.87f * x - 3.0f * x * x - 0.275f + tint * 0.066f;
  const Vector gain = white(0.31271f, 0.32902f).cwiseQuotient(white(x, y));
  return cones.inverse() * gain.asDiagonal() * cones;
}

// What the eye's rods add where there is little light, after Kirk and O'Brien
// (2011) and Cao et al. (2008), with the numbers Google's Filament (Apache
// License 2.0) works them out by.
struct Night {
  // Of BT.709 light: what the three cones and the rods take in of it.
  Matrix cones = rows({7.696847f, 18.424824f, 2.068096f, 2.431137f, 18.697937f,
                       3.012463f, 0.289117f, 1.401833f, 13.792292f});
  Vector rods{0.466386f, 15.564362f, 10.059963f};
  Matrix back = cones.inverse();
  Vector most{0.63721f, 0.39242f, 1.6064f}; // the cones' sensitivity
  Vector much{0.2f, 0.2f, 0.3f};            // how much of the rods each gets
  Matrix opponent =
      rows({-0.5f, 0.0f, 0.5f, 0.5f, 0.0f, 0.5f, 0.0f, 1.0f, 1.0f});
  Matrix response;

  Night() {
    constexpr float kScale = 45.0f, kStill = 10.0f, kSurround = 0.6f,
                    kWhite = 0.139f, kLong = 0.6189f;
    response = kScale / kStill *
               rows({-(kSurround + kWhite), 1.0f + kSurround * kWhite, 0.0f,
                     kLong * kSurround, (1.0f - kLong) * kSurround, 1.0f,
                     kLong * kStill, (1.0f - kLong) * kStill, 0.0f}) *
               much.cwiseQuotient(most).asDiagonal();
  }

  Vector seen(const Vector &light, float adaptation) const {
    // To where eyes begin to go over to their rods.
    constexpr float kExposure = 380.0f;
    const Vector in = light * kExposure;
    const Vector q = cones * in;
    const float rod = rods.dot(in);
    const Vector held =
        (1.0f + (0.33f / most.array() * (q + much * rod).array()).max(0.0f))
            .rsqrt();
    const Vector added = opponent * (response * held) * (rod * adaptation);
    return back * (q + added) / kExposure;
  }
};

// One look, ready for many colours.
class Worker {
public:
  explicit Worker(const PhColorLook &look) : _look(look) {
    static const PhColorLook kNone;
    Matrix mixer;
    mixer.row(0) = look.mixerRed.toEigen().transpose();
    mixer.row(1) = look.mixerGreen.toEigen().transpose();
    mixer.row(2) = look.mixerBlue.toEigen().transpose();
    _light = mixer * (look.temperature != 0.0f || look.tint != 0.0f
                          ? balance(look.temperature, look.tint)
                          : Matrix(Matrix::Identity()));
    _byLight = look.nightAdaptation > 0.0f || !_light.isIdentity(0.0f);
    _ranges = look.shadows != kNone.shadows ||
              look.midtones != kNone.midtones ||
              look.highlights != kNone.highlights;
    _power = look.power != kNone.power;
    _vibrance = look.vibrance != 1.0f;
    _curve = look.shadowGamma != kNone.shadowGamma ||
             look.midPoint != kNone.midPoint ||
             look.highlightScale != kNone.highlightScale;
  }

  // `light` is the signal's, which a table has worked out before.
  Vector operator()(const Vector &signal, const Vector &light) const {
    static const Night kNight;
    Vector v = signal;
    if (_byLight) {
      Vector lit = light;
      if (_look.nightAdaptation > 0.0f)
        lit = kNight.seen(lit, _look.nightAdaptation);
      lit = _light * lit;
      v = lit.array().max(0.0f).pow(1.0f / kGamma);
    }
    if (_ranges) {
      const float y = v.dot(kLuma);
      const PhVector4f &at = _look.tonalRanges;
      const float low = 1.0f - smooth(at.x(), at.y(), y);
      const float high = smooth(at.z(), at.w(), y);
      v = v.cwiseProduct(of(_look.shadows) * low +
                         of(_look.midtones) * (1.0f - low - high) +
                         of(_look.highlights) * high);
    }
    v = v.cwiseProduct(of(_look.slope)) + _look.offset.toEigen();
    if (_power)
      for (int i = 0; i < 3; ++i)
        if (v[i] > 0.0f)
          v[i] = std::pow(v[i], std::max(_look.power[i], 1e-5f));
    if (_vibrance) {
      // Most where there is least colour, and half as much for a red, which is
      // most often skin.
      const float most = std::max(v.maxCoeff(), 1e-5f);
      const float colourful =
          std::clamp((most - v.minCoeff()) / most, 0.0f, 1.0f);
      const float red =
          std::clamp((v[0] - std::max(v[1], v[2])) / most, 0.0f, 1.0f);
      const float much = 1.0f + (_look.vibrance - 1.0f) * (1.0f - colourful) *
                                    (1.0f - 0.5f * red);
      v = Vector::Constant((1.0f - much) * v.dot(kLuma)) + much * v;
    }
    if (_curve)
      for (int i = 0; i < 3; ++i) {
        const float point = std::max(_look.midPoint[i], 1e-5f);
        const float gamma = std::max(_look.shadowGamma[i], 1e-5f);
        v[i] = v[i] <= point
                   ? point * std::pow(std::max(v[i], 0.0f) / point, gamma)
                   : _look.highlightScale[i] * (v[i] - point) + point;
      }
    return v.cwiseMax(0.0f).cwiseMin(1.0f);
  }

private:
  const PhColorLook &_look;
  Matrix _light;
  bool _byLight = false, _ranges = false, _power = false, _vibrance = false,
       _curve = false;
};

} // namespace

bool PhColorLook::operator==(const PhColorLook &other) const = default;

PhColor PhColorLook::apply(const PhColor &color) const {
  const Vector signal = of(color);
  const Vector light = signal.array().max(0.0f).pow(kGamma);
  const Vector out = Worker(*this)(signal, light);
  return {out[0], out[1], out[2], color.a};
}

PhColorLut PhColorLook::bake(const PhColorLut *after, float amount) const {
  // Close enough together for what is between two entries, and for the other
  // table's: it is worked into the same.
  constexpr int kLeast = 33, kMost = 65;
  const bool both = after && after->isValid() && amount > 0.0f;
  const int size = both ? std::clamp(after->size(), kLeast, kMost) : kLeast;
  amount = std::min(amount, 1.0f);

  PhColorLut table = PhColorLut::identity(size);
  std::vector<float> lights(static_cast<size_t>(size));
  for (int i = 0; i < size; ++i)
    lights[i] = std::pow(table.inputAt(i), kGamma);

  const Worker worker(*this);
  for (int b = 0; b < size; ++b)
    for (int g = 0; g < size; ++g)
      for (int r = 0; r < size; ++r) {
        const Vector out =
            worker(Vector(table.inputAt(r), table.inputAt(g), table.inputAt(b)),
                   Vector(lights[r], lights[g], lights[b]));
        PhColor color(out[0], out[1], out[2], 1.0f);
        if (both) {
          const PhColor looked = after->sample(color);
          color = PhColor(std::lerp(color.r, looked.r, amount),
                          std::lerp(color.g, looked.g, amount),
                          std::lerp(color.b, looked.b, amount), 1.0f);
        }
        table.setEntry(r, g, b, color);
      }
  return table;
}
