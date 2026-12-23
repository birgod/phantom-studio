#include "core/PhColorSpace.hpp"

#include <algorithm>
#include <cmath>

#include <Eigen/Dense>

namespace {

// ST 2084's constants, as the standard writes them.
constexpr double kPqM1 = 2610.0 / 16384.0;
constexpr double kPqM2 = 2523.0 / 4096.0 * 128.0;
constexpr double kPqC1 = 3424.0 / 4096.0;
constexpr double kPqC2 = 2413.0 / 4096.0 * 32.0;
constexpr double kPqC3 = 2392.0 / 4096.0 * 32.0;

// STD-B67's.
constexpr double kHlgA = 0.17883277;
constexpr double kHlgB = 1.0 - 4.0 * kHlgA;
const double kHlgC = 0.5 - kHlgA * std::log(4.0 * kHlgA);

// The system gamma BT.2100 gives a 1000 cd/m2 display.
constexpr double kHlgGamma = 1.2;

// The 2.2 the shaders decode SDR pictures with (tonemap.frag.hlsl).
constexpr double kSdrGamma = 2.2;

// Luminance of linear RGB on each set of primaries.
double luminance(const PhRgbF &rgb, PhColorPrimaries primaries) {
  if (primaries == PhColorPrimaries::BT2020)
    return 0.2627 * rgb.r + 0.6780 * rgb.g + 0.0593 * rgb.b;
  return 0.2126 * rgb.r + 0.7152 * rgb.g + 0.0722 * rgb.b;
}

PhRgbF apply(const double (&m)[3][3], const PhRgbF &rgb) {
  return {
      static_cast<float>(m[0][0] * rgb.r + m[0][1] * rgb.g + m[0][2] * rgb.b),
      static_cast<float>(m[1][0] * rgb.r + m[1][1] * rgb.g + m[1][2] * rgb.b),
      static_cast<float>(m[2][0] * rgb.r + m[2][1] * rgb.g + m[2][2] * rgb.b)};
}

template <class F> PhRgbF each(const PhRgbF &rgb, F f) {
  return {static_cast<float>(f(rgb.r)), static_cast<float>(f(rgb.g)),
          static_cast<float>(f(rgb.b))};
}

// HLG's OOTF: scene light (0-1) to display light in cd/m2, and back.
PhRgbF hlgSceneToDisplay(const PhRgbF &scene, PhColorPrimaries primaries) {
  const double ys = std::max(luminance(scene, primaries), 0.0);
  const double gain = kPhHlgDisplayPeakNits * std::pow(ys, kHlgGamma - 1.0);
  return each(scene, [&](double e) { return gain * e; });
}

PhRgbF hlgDisplayToScene(const PhRgbF &display, PhColorPrimaries primaries) {
  const double yd =
      std::max(luminance(display, primaries), 0.0) / kPhHlgDisplayPeakNits;
  if (yd <= 0.0)
    return {};
  // Ys = Yd^(1/gamma), and E = Fd / (Lw Ys^(gamma - 1)).
  const double ys = std::pow(yd, 1.0 / kHlgGamma);
  const double gain =
      1.0 / (kPhHlgDisplayPeakNits * std::pow(ys, kHlgGamma - 1.0));
  return each(display, [&](double f) { return f * gain; });
}

Eigen::Vector3d xyzOf(const PhChromaticity &at) {
  return {at.x, at.y, 1.0 - at.x - at.y};
}

// Of a brightness of one.
Eigen::Vector3d whiteOf(const PhChromaticity &at) { return xyzOf(at) / at.y; }

Eigen::Matrix3d rgbToXyz(const PhHdrMasteringPrimaries &primaries) {
  Eigen::Matrix3d m;
  m << xyzOf(primaries.red), xyzOf(primaries.green), xyzOf(primaries.blue);
  // As much of each as makes white.
  const Eigen::Vector3d scale = m.inverse() * whiteOf(primaries.white);
  return m * scale.asDiagonal();
}

} // namespace

std::array<float, 9> phPrimariesToBt709(const PhHdrMasteringPrimaries &from) {
  const PhHdrMasteringPrimaries bt709{
      {0.64, 0.33}, {0.30, 0.60}, {0.15, 0.06}, {0.3127, 0.3290}};
  Eigen::Matrix3d cones;
  cones << 0.8951, 0.2664, -0.1614, //
      -0.7502, 1.7135, 0.0367,      //
      0.0389, -0.0685, 1.0296;
  const Eigen::Vector3d gain =
      (cones * whiteOf(bt709.white)).cwiseQuotient(cones * whiteOf(from.white));
  const Eigen::Matrix3d m = rgbToXyz(bt709).inverse() * cones.inverse() *
                            gain.asDiagonal() * cones * rgbToXyz(from);
  std::array<float, 9> rows{};
  for (int i = 0; i < 9; ++i)
    rows[static_cast<size_t>(i)] = std::isfinite(m(i / 3, i % 3))
                                       ? static_cast<float>(m(i / 3, i % 3))
                                       : (i % 4 == 0 ? 1.0f : 0.0f);
  return rows;
}

float phPqToNits(float signal) {
  const double e = std::pow(std::clamp<double>(signal, 0.0, 1.0), 1.0 / kPqM2);
  const double y =
      std::pow(std::max(e - kPqC1, 0.0) / (kPqC2 - kPqC3 * e), 1.0 / kPqM1);
  return static_cast<float>(y * 10000.0);
}

float phNitsToPq(float nits) {
  const double y =
      std::pow(std::clamp<double>(nits, 0.0, 10000.0) / 10000.0, kPqM1);
  return static_cast<float>(
      std::pow((kPqC1 + kPqC2 * y) / (1.0 + kPqC3 * y), kPqM2));
}

float phHlgToScene(float signal) {
  const double e = std::clamp<double>(signal, 0.0, 1.0);
  if (e <= 0.5)
    return static_cast<float>(e * e / 3.0);
  return static_cast<float>((std::exp((e - kHlgC) / kHlgA) + kHlgB) / 12.0);
}

float phSceneToHlg(float scene) {
  const double e = std::clamp<double>(scene, 0.0, 1.0);
  if (e <= 1.0 / 12.0)
    return static_cast<float>(std::sqrt(3.0 * e));
  return static_cast<float>(kHlgA * std::log(12.0 * e - kHlgB) + kHlgC);
}

PhRgbF phConvertPrimaries(const PhRgbF &rgb, PhColorPrimaries from,
                          PhColorPrimaries to) {
  static constexpr double k2020To709[3][3] = {
      {1.6604910, -0.5876411, -0.0728499},
      {-0.1245505, 1.1328999, -0.0083494},
      {-0.0181508, -0.1005789, 1.1187297}};
  static constexpr double k709To2020[3][3] = {
      {0.6274040, 0.3292820, 0.0433136},
      {0.0690970, 0.9195400, 0.0113612},
      {0.0163916, 0.0880132, 0.8955950}};
  if (from == to)
    return rgb;
  return apply(from == PhColorPrimaries::BT2020 ? k2020To709 : k709To2020, rgb);
}

PhRgbF phSignalToLinear(const PhRgbF &signal, const PhColorSpace &space) {
  PhRgbF light; // on the signal's primaries, 1.0 being reference white
  switch (space.transfer) {
  case PhColorTransfer::Sdr:
    light = each(signal, [](double v) {
      return std::copysign(std::pow(std::abs(v), kSdrGamma), v);
    });
    break;
  case PhColorTransfer::Linear:
    light = signal;
    break;
  case PhColorTransfer::Pq:
    light = each(signal, [](double v) {
      return phPqToNits(static_cast<float>(v)) / kPhReferenceWhiteNits;
    });
    break;
  case PhColorTransfer::Hlg: {
    const PhRgbF scene = each(
        signal, [](double v) { return phHlgToScene(static_cast<float>(v)); });
    light = each(hlgSceneToDisplay(scene, space.primaries),
                 [](double nits) { return nits / kPhReferenceWhiteNits; });
    break;
  }
  }
  return phConvertPrimaries(light, space.primaries, PhColorPrimaries::BT709);
}

PhRgbF phLinearToSignal(const PhRgbF &linear, const PhColorSpace &space) {
  const PhRgbF light =
      phConvertPrimaries(linear, PhColorPrimaries::BT709, space.primaries);
  switch (space.transfer) {
  case PhColorTransfer::Sdr:
    return each(light, [](double v) {
      return std::copysign(std::pow(std::abs(v), 1.0 / kSdrGamma), v);
    });
  case PhColorTransfer::Linear:
    return light;
  case PhColorTransfer::Pq:
    return each(light, [](double v) {
      return phNitsToPq(static_cast<float>(v * kPhReferenceWhiteNits));
    });
  case PhColorTransfer::Hlg: {
    const PhRgbF display = each(light, [](double v) {
      return std::clamp(v * kPhReferenceWhiteNits, 0.0,
                        static_cast<double>(kPhHlgDisplayPeakNits));
    });
    return each(hlgDisplayToScene(display, space.primaries),
                [](double e) { return phSceneToHlg(static_cast<float>(e)); });
  }
  }
  return light;
}

PhRgbF phToneMapToSdr(const PhRgbF &linear) {
  constexpr double kKnee = 0.75;
  const PhRgbF rgb = each(linear, [](double v) { return std::max(v, 0.0); });
  const double peak = std::max({rgb.r, rgb.g, rgb.b});
  if (peak <= kKnee)
    return rgb;
  // Past the knee, an exponential approach to white whose slope at the knee
  // is one: no visible crease where the roll-off begins.
  const double rolled =
      kKnee + (1.0 - kKnee) * (1.0 - std::exp(-(peak - kKnee) / (1.0 - kKnee)));
  return each(rgb, [&](double v) { return v * rolled / peak; });
}
