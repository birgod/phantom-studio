#include "math/PhCameraIntrinsics.hpp"

#include "reflection/PhReflection.hpp"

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

double fisheyeSlope(const std::array<float, 8> &c, double theta) {
  const double t2 = theta * theta;
  return 1.0 + t2 * (3.0 * c[0] +
                     t2 * (5.0 * c[1] + t2 * (7.0 * c[2] + t2 * 9.0 * c[3])));
}

// Whether the image still moves outwards all the way to `theta`. Fitted
// polynomials turn back somewhere past what they were fitted on, after which
// they would put what is behind the lens in the middle of the picture.
bool fisheyeRisesTo(const std::array<float, 8> &c, double theta) {
  constexpr double kStep = 0.1;
  constexpr double kSureBelow = 1.0;
  for (double at = kSureBelow; at < theta; at += kStep)
    if (fisheyeSlope(c, at) <= 0.0)
      return false;
  return fisheyeSlope(c, theta) > 0.0;
}

// The furthest off axis an image still rises to, up to `limit`.
double fisheyeReach(const std::array<float, 8> &c, double limit) {
  constexpr double kStep = 0.01;
  for (double at = kStep; at < limit; at += kStep)
    if (fisheyeSlope(c, at) <= 0.0)
      return at - kStep;
  return limit;
}

// The angle off axis whose image is thetaD away from the middle.
double fisheyeTheta(const std::array<float, 8> &c, double thetaD,
                    double maxTheta) {
  maxTheta = fisheyeReach(c, maxTheta);
  double theta = std::min(thetaD, maxTheta);
  for (int i = 0; i < 20; ++i) {
    const double slope = fisheyeSlope(c, theta);
    if (!(std::abs(slope) > 1e-9))
      break;
    const double step = (fisheyeAngle(c, theta) - thetaD) / slope;
    theta = std::clamp(theta - step, 0.0, maxTheta);
    if (std::abs(step) < 1e-12)
      break;
  }
  return theta;
}

Point fisheyeUndistort(const std::array<float, 8> &c, Point p) {
  constexpr double kMaxTheta = std::numbers::pi / 2.0 - 1e-4;
  const double thetaD = std::hypot(p.x, p.y);
  if (thetaD < 1e-12)
    return p;
  const double theta = fisheyeTheta(c, thetaD, kMaxTheta);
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

bool PhCameraIntrinsics::projectDirection(const PhVector3f &direction,
                                          PhVector2f &pixel) const {
  const float length = direction.norm();
  if (!(length > 0.0f))
    return false;
  if (distortion == PhLensDistortion::KannalaBrandt4 && hasDistortion()) {
    const double r = std::hypot(direction.x(), direction.y());
    const double theta = std::atan2(r, static_cast<double>(direction.z()));
    if (!fisheyeRisesTo(coeffs, theta))
      return false;
    const double scale =
        r > 1e-12 ? fisheyeAngle(coeffs, theta) / r : 1.0 / length;
    pixel = PhVector2f(static_cast<float>(direction.x() * scale) * fx + cx,
                       static_cast<float>(direction.y() * scale) * fy + cy);
    return true;
  }
  // Beyond this a polynomial in the tangent says nothing of any real lens.
  if (direction.z() < 0.05f * length)
    return false;
  pixel = project(direction);
  return true;
}

PhVector3f PhCameraIntrinsics::rayThrough(float u, float v) const {
  const double x = (u - cx) / fx;
  const double y = (v - cy) / fy;
  if (distortion == PhLensDistortion::KannalaBrandt4 && hasDistortion()) {
    constexpr double kMaxTheta = std::numbers::pi - 1e-4;
    const double thetaD = std::hypot(x, y);
    if (thetaD < 1e-12)
      return PhVector3f(0.0f, 0.0f, 1.0f);
    const double theta = fisheyeTheta(coeffs, thetaD, kMaxTheta);
    const double along = std::sin(theta) / thetaD;
    return PhVector3f(static_cast<float>(x * along),
                      static_cast<float>(y * along),
                      static_cast<float>(std::cos(theta)));
  }
  const PhVector2f n =
      undistort(PhVector2f(static_cast<float>(x), static_cast<float>(y)));
  return PhVector3f(PhVector3f(n.x(), n.y(), 1.0f).normalized());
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

PhIdealFrame PhCameraIntrinsics::straightFrame() const {
  PhIdealFrame frame;
  if (!isValid())
    return frame;
  frame.left = (-0.5f - cx) / fx;
  frame.right = (static_cast<float>(width) - 0.5f - cx) / fx;
  frame.top = (-0.5f - cy) / fy;
  frame.bottom = (static_cast<float>(height) - 0.5f - cy) / fy;
  return frame;
}

PhIdealFrame PhCameraIntrinsics::coverFrame(float mostOverscan, int columns,
                                            int rows) const {
  const PhIdealFrame frame = straightFrame();
  if (!isValid() || !hasDistortion())
    return frame;
  columns = std::max(columns, 2);
  rows = std::max(rows, 2);
  PhIdealFrame cover = frame;
  for (int row = 0; row < rows; ++row)
    for (int column = 0; column < columns; ++column) {
      const float px = static_cast<float>(column) /
                           static_cast<float>(columns - 1) *
                           static_cast<float>(width) -
                       0.5f;
      const float py = static_cast<float>(row) / static_cast<float>(rows - 1) *
                           static_cast<float>(height) -
                       0.5f;
      const PhVector2f ray =
          undistort(PhVector2f((px - cx) / fx, (py - cy) / fy));
      cover.left = std::min(cover.left, ray.x());
      cover.right = std::max(cover.right, ray.x());
      cover.top = std::min(cover.top, ray.y());
      cover.bottom = std::max(cover.bottom, ray.y());
    }
  const float spareX = 0.5f * frame.width() * (mostOverscan - 1.0f);
  const float spareY = 0.5f * frame.height() * (mostOverscan - 1.0f);
  cover.left = std::max(cover.left, frame.left - spareX);
  cover.right = std::min(cover.right, frame.right + spareX);
  cover.top = std::max(cover.top, frame.top - spareY);
  cover.bottom = std::min(cover.bottom, frame.bottom + spareY);
  return cover;
}

PhMatrix4f phOverscanMatrix(const PhIdealFrame &frame,
                            const PhIdealFrame &wider) {
  PhMatrix4f out = PhMatrix4f::Identity();
  if (wider.width() <= 0.0f || wider.height() <= 0.0f)
    return out;
  const float a = frame.width() / wider.width();
  const float d = frame.height() / wider.height();
  out(0, 0) = a;
  out(0, 3) = 2.0f * (frame.left - wider.left) / wider.width() - 1.0f + a;
  out(1, 1) = d;
  out(1, 3) = 1.0f - 2.0f * (frame.top - wider.top) / wider.height() - d;
  return out;
}
