#include "calibration/PhLensTable.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace {

constexpr float kSamePosition = 1e-4f;

// What is interpolated, per point.
enum Channel {
  kLogFy,
  kLogPixelAspect,
  kCx,
  kCy,
  kCoefficients, // and the 7 after it
  kNodalOffset = kCoefficients + 8,
  kChannels,
};
using Channels = std::array<double, kChannels>;

// The monotone cubic slopes (Fritsch-Carlson) through these values.
std::vector<double> monotoneSlopes(const std::vector<double> &x,
                                   const std::vector<double> &y) {
  const size_t n = x.size();
  std::vector<double> slopes(n, 0.0);
  if (n < 2)
    return slopes;
  std::vector<double> secant(n - 1);
  for (size_t i = 0; i + 1 < n; ++i)
    secant[i] = (y[i + 1] - y[i]) / (x[i + 1] - x[i]);
  slopes[0] = secant[0];
  slopes[n - 1] = secant[n - 2];
  for (size_t i = 1; i + 1 < n; ++i)
    if (secant[i - 1] * secant[i] > 0.0)
      slopes[i] = 0.5 * (secant[i - 1] + secant[i]);
  for (size_t i = 0; i + 1 < n; ++i) {
    if (secant[i] == 0.0) {
      slopes[i] = slopes[i + 1] = 0.0;
      continue;
    }
    const double a = slopes[i] / secant[i];
    const double b = slopes[i + 1] / secant[i];
    const double length = a * a + b * b;
    if (length > 9.0) {
      const double t = 3.0 / std::sqrt(length);
      slopes[i] = t * a * secant[i];
      slopes[i + 1] = t * b * secant[i];
    }
  }
  return slopes;
}

double hermite(double x0, double x1, double y0, double y1, double m0, double m1,
               double x) {
  const double h = x1 - x0;
  const double t = (x - x0) / h;
  const double t2 = t * t;
  const double t3 = t2 * t;
  return (2.0 * t3 - 3.0 * t2 + 1.0) * y0 + (t3 - 2.0 * t2 + t) * h * m0 +
         (-2.0 * t3 + 3.0 * t2) * y1 + (t3 - t2) * h * m1;
}

// Index of the segment holding x, for sorted positions of at least two.
size_t segmentOf(const std::vector<double> &positions, double x) {
  const auto after = std::upper_bound(positions.begin(), positions.end(), x);
  const size_t index = static_cast<size_t>(after - positions.begin());
  return std::clamp<size_t>(index, 1, positions.size() - 1) - 1;
}

// The radius a coefficient sees at the edge of the picture, and to what power:
// multiplied, the coefficient is what it does there.
struct Scale {
  double radius = 1.0;
  std::array<int, 8> powers{};
};

Scale scaleOf(PhLensDistortion model, double height, double fy) {
  Scale scale;
  const double edge = 0.5 * height / fy;
  if (model == PhLensDistortion::KannalaBrandt4) {
    // k1..k4 multiply the angle's powers.
    scale.radius = std::atan(edge);
    scale.powers = {2, 4, 6, 8, 0, 0, 0, 0};
  } else {
    // k1 k2 p1 p2 k3 k4 k5 k6
    scale.radius = edge;
    scale.powers = {2, 4, 1, 1, 6, 2, 4, 6};
  }
  return scale;
}

struct Curve {
  double focus = 0.0;
  std::vector<double> zooms;
  std::vector<Channels> values;
  std::vector<Channels> slopes;

  Channels at(double zoom) const {
    if (values.size() == 1 || zoom <= zooms.front())
      return values.front();
    if (zoom >= zooms.back())
      return values.back();
    const size_t i = segmentOf(zooms, zoom);
    Channels out;
    for (size_t c = 0; c < out.size(); ++c)
      out[c] = hermite(zooms[i], zooms[i + 1], values[i][c], values[i + 1][c],
                       slopes[i][c], slopes[i + 1][c], zoom);
    return out;
  }
};

float readCurve(const std::vector<PhLensCurvePoint> &sorted, float at) {
  if (sorted.empty())
    return 0.0f;
  if (at <= sorted.front().at)
    return sorted.front().value;
  if (at >= sorted.back().at)
    return sorted.back().value;
  std::vector<double> x, y;
  x.reserve(sorted.size());
  y.reserve(sorted.size());
  for (const PhLensCurvePoint &point : sorted) {
    x.push_back(point.at);
    y.push_back(point.value);
  }
  const auto slopes = monotoneSlopes(x, y);
  const size_t i = segmentOf(x, at);
  return static_cast<float>(
      hermite(x[i], x[i + 1], y[i], y[i + 1], slopes[i], slopes[i + 1], at));
}

void sortCurve(std::vector<PhLensCurvePoint> &curve) {
  std::ranges::stable_sort(curve, {}, &PhLensCurvePoint::at);
  const auto repeat =
      std::ranges::unique(curve, [](const auto &a, const auto &b) {
        return std::abs(a.at - b.at) < kSamePosition;
      });
  curve.erase(repeat.begin(), repeat.end());
}

} // namespace

struct PhLensTable::Impl {
  int width = 1920;
  int height = 1080;
  PhLensDistortion distortion = PhLensDistortion::BrownConrady;
  std::vector<PhLensPoint> points;
  std::vector<PhLensCurvePoint> focusDistances;
  std::vector<PhLensCurvePoint> apertures;
  std::vector<Curve> curves; // by focus

  Channels channelsOf(const PhLensPoint &point) const {
    Channels out{};
    out[kLogFy] = std::log(static_cast<double>(point.fy));
    out[kLogPixelAspect] =
        std::log(static_cast<double>(point.fx) / static_cast<double>(point.fy));
    out[kCx] = point.cx;
    out[kCy] = point.cy;
    const Scale scale = scaleOf(distortion, height, point.fy);
    for (size_t i = 0; i < 8 && i < point.coeffs.size(); ++i)
      out[kCoefficients + i] =
          point.coeffs[i] * std::pow(scale.radius, scale.powers[i]);
    out[kNodalOffset] = point.nodalOffset;
    return out;
  }

  // The curves, whenever what they are made of changes.
  void rebuild() {
    curves.clear();
    std::vector<PhLensPoint> sorted;
    for (const PhLensPoint &point : points)
      if (point.fx > 0.0f && point.fy > 0.0f)
        sorted.push_back(point);
    std::ranges::stable_sort(sorted, [](const auto &a, const auto &b) {
      return a.focus != b.focus ? a.focus < b.focus : a.zoom < b.zoom;
    });
    for (const PhLensPoint &point : sorted) {
      if (curves.empty() ||
          std::abs(curves.back().focus - point.focus) >= kSamePosition) {
        curves.emplace_back();
        curves.back().focus = point.focus;
      }
      Curve &curve = curves.back();
      if (!curve.zooms.empty() &&
          std::abs(curve.zooms.back() - point.zoom) < kSamePosition)
        continue;
      curve.zooms.push_back(point.zoom);
      curve.values.push_back(channelsOf(point));
    }
    for (Curve &curve : curves) {
      curve.slopes.assign(curve.values.size(), Channels{});
      for (size_t c = 0; c < kChannels; ++c) {
        std::vector<double> y(curve.values.size());
        for (size_t i = 0; i < y.size(); ++i)
          y[i] = curve.values[i][c];
        const auto slopes = monotoneSlopes(curve.zooms, y);
        for (size_t i = 0; i < y.size(); ++i)
          curve.slopes[i][c] = slopes[i];
      }
    }
  }
};

PhLensTable::PhLensTable() : _impl(std::make_unique<Impl>()) {}
PhLensTable::~PhLensTable() = default;
PhLensTable::PhLensTable(const PhLensTable &other)
    : _impl(std::make_unique<Impl>(*other._impl)) {}
PhLensTable &PhLensTable::operator=(const PhLensTable &other) {
  if (this != &other)
    *_impl = *other._impl;
  return *this;
}

int PhLensTable::width() const { return _impl->width; }
int PhLensTable::height() const { return _impl->height; }

void PhLensTable::setFrame(int width, int height) {
  _impl->width = width;
  _impl->height = height;
  _impl->rebuild();
}

PhLensDistortion PhLensTable::distortion() const { return _impl->distortion; }

void PhLensTable::setDistortion(PhLensDistortion model) {
  _impl->distortion = model;
  _impl->rebuild();
}

const std::vector<PhLensPoint> &PhLensTable::points() const {
  return _impl->points;
}

void PhLensTable::setPoints(std::vector<PhLensPoint> points) {
  _impl->points = std::move(points);
  _impl->rebuild();
}

void PhLensTable::addPoint(const PhLensPoint &point) {
  auto &points = _impl->points;
  const auto same = std::ranges::find_if(points, [&](const PhLensPoint &p) {
    return std::abs(p.zoom - point.zoom) < kSamePosition &&
           std::abs(p.focus - point.focus) < kSamePosition;
  });
  if (same != points.end())
    *same = point;
  else
    points.push_back(point);
  _impl->rebuild();
}

const std::vector<PhLensCurvePoint> &PhLensTable::focusDistances() const {
  return _impl->focusDistances;
}

void PhLensTable::setFocusDistances(std::vector<PhLensCurvePoint> curve) {
  sortCurve(curve);
  _impl->focusDistances = std::move(curve);
}

const std::vector<PhLensCurvePoint> &PhLensTable::apertures() const {
  return _impl->apertures;
}

void PhLensTable::setApertures(std::vector<PhLensCurvePoint> curve) {
  sortCurve(curve);
  _impl->apertures = std::move(curve);
}

PhLensState PhLensTable::evaluate(float zoom, float focus, float iris) const {
  PhLensState state;
  state.focusDistance = readCurve(_impl->focusDistances, focus);
  state.aperture = readCurve(_impl->apertures, iris);
  const auto &curves = _impl->curves;
  if (curves.empty())
    return state;

  Channels channels;
  if (curves.size() == 1 || focus <= curves.front().focus) {
    channels = curves.front().at(zoom);
  } else if (focus >= curves.back().focus) {
    channels = curves.back().at(zoom);
  } else {
    size_t i = 0;
    while (i + 2 < curves.size() && focus >= curves[i + 1].focus)
      ++i;
    const double t =
        (focus - curves[i].focus) / (curves[i + 1].focus - curves[i].focus);
    const Channels a = curves[i].at(zoom);
    const Channels b = curves[i + 1].at(zoom);
    for (size_t c = 0; c < channels.size(); ++c)
      channels[c] = a[c] + (b[c] - a[c]) * t;
  }

  PhCameraIntrinsics &k = state.intrinsics;
  const double fy = std::exp(channels[kLogFy]);
  k.width = _impl->width;
  k.height = _impl->height;
  k.fy = static_cast<float>(fy);
  k.fx = static_cast<float>(fy * std::exp(channels[kLogPixelAspect]));
  k.cx = static_cast<float>(channels[kCx]);
  k.cy = static_cast<float>(channels[kCy]);
  k.distortion = _impl->distortion;
  const Scale scale = scaleOf(_impl->distortion, _impl->height, fy);
  for (size_t i = 0; i < 8; ++i)
    k.coeffs[i] = static_cast<float>(channels[kCoefficients + i] /
                                     std::pow(scale.radius, scale.powers[i]));
  state.nodalOffset = static_cast<float>(channels[kNodalOffset]);
  return state;
}

bool PhLensTable::operator==(const PhLensTable &other) const {
  return _impl->width == other._impl->width &&
         _impl->height == other._impl->height &&
         _impl->distortion == other._impl->distortion &&
         _impl->points == other._impl->points &&
         _impl->focusDistances == other._impl->focusDistances &&
         _impl->apertures == other._impl->apertures;
}

PH_REGISTRATION {
  PhType<PhLensPoint>("LensPoint")
      .module("Calibration")
      .constructor<>()
      .property("zoom", &PhLensPoint::zoom)
      .property("focus", &PhLensPoint::focus)
      .property("fx", &PhLensPoint::fx)
      .property("fy", &PhLensPoint::fy)
      .property("cx", &PhLensPoint::cx)
      .property("cy", &PhLensPoint::cy)
      .property("coeffs", &PhLensPoint::coeffs)
      .property("nodalOffset", &PhLensPoint::nodalOffset);

  PhType<PhLensCurvePoint>("LensCurvePoint")
      .module("Calibration")
      .constructor<>()
      .property("at", &PhLensCurvePoint::at)
      .property("value", &PhLensCurvePoint::value);
}
