#include "PhCameraIntrinsics.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace {

struct Point {
  double x;
  double y;
};

// OpenCV's polynomial: ideal -> distorted for Brown-Conrady, and the other way
// for the inverse model.
Point brownConrady(const std::array<float, 8> &c, Point p) {
  const double r2 = p.x * p.x + p.y * p.y;
  const double r4 = r2 * r2;
  const double r6 = r4 * r2;
  const double radial = (1.0 + c[0] * r2 + c[1] * r4 + c[4] * r6) /
                        (1.0 + c[5] * r2 + c[6] * r4 + c[7] * r6);
  return {p.x * radial + 2.0 * c[2] * p.x * p.y + c[3] * (r2 + 2.0 * p.x * p.x),
          p.y * radial + c[2] * (r2 + 2.0 * p.y * p.y) +
              2.0 * c[3] * p.x * p.y};
}

// The point the polynomial takes to `target`, by Newton from the target itself.
// Stops where it can get no further: a table of strong distortion can fold, and
// a pixel past the fold has no answer to find.
Point invertBrownConrady(const std::array<float, 8> &c, Point target) {
  constexpr int kIterations = 30;
  constexpr double kTolerance = 1e-12;
  constexpr double kStep = 1e-6;
  Point p = target;
  for (int i = 0; i < kIterations; ++i) {
    const Point at = brownConrady(c, p);
    const double ex = at.x - target.x;
    const double ey = at.y - target.y;
    if (ex * ex + ey * ey < kTolerance * kTolerance)
      break;
    const Point dx = brownConrady(c, {p.x + kStep, p.y});
    const Point dy = brownConrady(c, {p.x, p.y + kStep});
    const double a = (dx.x - at.x) / kStep;
    const double b = (dy.x - at.x) / kStep;
    const double d = (dx.y - at.y) / kStep;
    const double e = (dy.y - at.y) / kStep;
    const double det = a * e - b * d;
    if (!(std::abs(det) > 1e-12))
      break;
    p.x -= (e * ex - b * ey) / det;
    p.y -= (a * ey - d * ex) / det;
  }
  return p;
}

double fisheyeAngle(const std::array<float, 8> &c, double theta) {
  const double t2 = theta * theta;
  return theta * (1.0 + t2 * (c[0] + t2 * (c[1] + t2 * (c[2] + t2 * c[3]))));
}

Point fisheyeDistort(const std::array<float, 8> &c, Point p) {
  const double r = std::hypot(p.x, p.y);
  if (r < 1e-12)
    return p;
  const double scale = fisheyeAngle(c, std::atan(r)) / r;
  return {p.x * scale, p.y * scale};
}

Point fisheyeUndistort(const std::array<float, 8> &c, Point p) {
  constexpr double kMaxTheta = std::numbers::pi / 2.0 - 1e-4;
  const double thetaD = std::hypot(p.x, p.y);
  if (thetaD < 1e-12)
    return p;
  double theta = std::min(thetaD, kMaxTheta);
  for (int i = 0; i < 20; ++i) {
    const double t2 = theta * theta;
    const double slope =
        1.0 + t2 * (3.0 * c[0] +
                    t2 * (5.0 * c[1] + t2 * (7.0 * c[2] + t2 * 9.0 * c[3])));
    if (!(std::abs(slope) > 1e-9))
      break;
    const double step = (fisheyeAngle(c, theta) - thetaD) / slope;
    theta = std::clamp(theta - step, 0.0, kMaxTheta);
    if (std::abs(step) < 1e-12)
      break;
  }
  const double scale = std::tan(theta) / thetaD;
  return {p.x * scale, p.y * scale};
}

PhVector2f toVector(Point p) {
  return PhVector2f(static_cast<float>(p.x), static_cast<float>(p.y));
}

} // namespace

bool PhCameraIntrinsics::hasDistortion() const {
  return distortion != PhLensDistortion::None &&
         std::ranges::any_of(coeffs, [](float c) { return c != 0.0f; });
}

PhVector2f PhCameraIntrinsics::distort(const PhVector2f &ideal) const {
  const Point p{ideal.x(), ideal.y()};
  if (!hasDistortion())
    return ideal;
  switch (distortion) {
  case PhLensDistortion::BrownConrady:
    return toVector(brownConrady(coeffs, p));
  case PhLensDistortion::InverseBrownConrady:
    return toVector(invertBrownConrady(coeffs, p));
  case PhLensDistortion::KannalaBrandt4:
    return toVector(fisheyeDistort(coeffs, p));
  default:
    return ideal;
  }
}

PhVector2f PhCameraIntrinsics::undistort(const PhVector2f &distorted) const {
  const Point p{distorted.x(), distorted.y()};
  if (!hasDistortion())
    return distorted;
  switch (distortion) {
  case PhLensDistortion::BrownConrady:
    return toVector(invertBrownConrady(coeffs, p));
  case PhLensDistortion::InverseBrownConrady:
    return toVector(brownConrady(coeffs, p));
  case PhLensDistortion::KannalaBrandt4:
    return toVector(fisheyeUndistort(coeffs, p));
  default:
    return distorted;
  }
}

PhVector2f PhCameraIntrinsics::project(const PhVector3f &point) const {
  const PhVector2f n =
      distort(PhVector2f(point.x() / point.z(), point.y() / point.z()));
  return PhVector2f(n.x() * fx + cx, n.y() * fy + cy);
}

PhVector3f PhCameraIntrinsics::deproject(float u, float v, float z) const {
  const PhVector2f n = undistort(PhVector2f((u - cx) / fx, (v - cy) / fy));
  return PhVector3f(n.x() * z, n.y() * z, z);
}

PhCameraIntrinsics PhCameraIntrinsics::resized(int newWidth,
                                               int newHeight) const {
  PhCameraIntrinsics k = *this;
  if (width <= 0 || height <= 0)
    return k;
  const float sx = static_cast<float>(newWidth) / static_cast<float>(width);
  const float sy = static_cast<float>(newHeight) / static_cast<float>(height);
  k.width = newWidth;
  k.height = newHeight;
  k.fx = fx * sx;
  k.fy = fy * sy;
  k.cx = (cx + 0.5f) * sx - 0.5f;
  k.cy = (cy + 0.5f) * sy - 0.5f;
  return k;
}

PhCameraIntrinsics PhCameraIntrinsics::filling(int newWidth,
                                               int newHeight) const {
  PhCameraIntrinsics k = *this;
  if (width <= 0 || height <= 0)
    return k;
  const float scale =
      std::max(static_cast<float>(newWidth) / static_cast<float>(width),
               static_cast<float>(newHeight) / static_cast<float>(height));
  k.width = newWidth;
  k.height = newHeight;
  k.fx = fx * scale;
  k.fy = fy * scale;
  k.cx = (cx + 0.5f) * scale -
         0.5f * (static_cast<float>(width) * scale -
                 static_cast<float>(newWidth)) -
         0.5f;
  k.cy = (cy + 0.5f) * scale -
         0.5f * (static_cast<float>(height) * scale -
                 static_cast<float>(newHeight)) -
         0.5f;
  return k;
}

PhCameraIntrinsics PhCameraIntrinsics::fromFovY(int width, int height,
                                                float fovYRadians) {
  PhCameraIntrinsics k;
  k.width = width;
  k.height = height;
  k.fy = 0.5f * static_cast<float>(height) / std::tan(0.5f * fovYRadians);
  k.fx = k.fy;
  // The middle of the image, in whole-coordinate pixel centres.
  k.cx = 0.5f * static_cast<float>(width - 1);
  k.cy = 0.5f * static_cast<float>(height - 1);
  return k;
}

PH_REGISTRATION {
  PhEnum<PhLensDistortion>("LensDistortion")
      .module("Math")
      .value("None", PhLensDistortion::None)
      .value("BrownConrady", PhLensDistortion::BrownConrady)
      .value("InverseBrownConrady", PhLensDistortion::InverseBrownConrady)
      .value("KannalaBrandt4", PhLensDistortion::KannalaBrandt4);

  PhType<PhCameraIntrinsics>("CameraIntrinsics")
      .module("Math")
      .constructor<>()
      .property("width", &PhCameraIntrinsics::width)
      .property("height", &PhCameraIntrinsics::height)
      .property("fx", &PhCameraIntrinsics::fx)
      .property("fy", &PhCameraIntrinsics::fy)
      .property("cx", &PhCameraIntrinsics::cx)
      .property("cy", &PhCameraIntrinsics::cy)
      .property("distortion", &PhCameraIntrinsics::distortion)
      .property(
          "coeffs",
          [](const PhCameraIntrinsics &k) {
            return std::vector<float>(k.coeffs.begin(), k.coeffs.end());
          },
          [](PhCameraIntrinsics &k, const std::vector<float> &values) {
            k.coeffs.fill(0.0f);
            std::copy_n(values.begin(),
                        std::min(values.size(), k.coeffs.size()),
                        k.coeffs.begin());
          })
      .method("project", &PhCameraIntrinsics::project)
      .params({"point"})
      .meta(PhMeta::ReadOnly, true)
      .method("deproject", &PhCameraIntrinsics::deproject)
      .params({"u", "v", "z"})
      .meta(PhMeta::ReadOnly, true)
      .method("resized", &PhCameraIntrinsics::resized)
      .params({"width", "height"})
      .meta(PhMeta::ReadOnly, true)
      .method("filling", &PhCameraIntrinsics::filling)
      .params({"width", "height"})
      .meta(PhMeta::ReadOnly, true);
}
