#include "calibration/PhCalibrationSolve.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <random>

#include <Eigen/Dense>

namespace {

using Mat3 = Eigen::Matrix3d;
using Mat4 = Eigen::Matrix4d;
using Vec2 = Eigen::Vector2d;
using Vec3 = Eigen::Vector3d;

Vec3 toVec(const PhVector3f &p) { return Vec3(p.x(), p.y(), p.z()); }

Mat4 toMat(const PhMatrix4f &m) { return m.toEigen().cast<double>(); }

PhMatrix4f toPh(const Mat4 &m) {
  PhMatrix4f out = PhMatrix4f::Identity();
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      out(r, c) = static_cast<float>(m(r, c));
  return out;
}

Mat4 poseOf(const Mat3 &R, const Vec3 &t) {
  Mat4 m = Mat4::Identity();
  m.topLeftCorner<3, 3>() = R;
  m.topRightCorner<3, 1>() = t;
  return m;
}

// The rotation taking each of `from` to its `to` as nearly as can be.
Mat3 bestRotation(const Mat3 &covariance) {
  Eigen::JacobiSVD<Mat3> svd(covariance,
                             Eigen::ComputeFullU | Eigen::ComputeFullV);
  Mat3 fix = Mat3::Identity();
  // A mirror fits as well as a rotation when the points are flat: not this.
  fix(2, 2) = (svd.matrixU() * svd.matrixV().transpose()).determinant() < 0.0
                  ? -1.0
                  : 1.0;
  return svd.matrixU() * fix * svd.matrixV().transpose();
}

Vec3 rotationLog(const Mat3 &R) {
  const Eigen::AngleAxisd turn(R);
  return turn.angle() * turn.axis();
}

Mat3 rotationExp(const Vec3 &v) {
  const double angle = v.norm();
  return angle < 1e-12 ? Mat3::Identity()
                       : Mat3(Eigen::AngleAxisd(angle, v / angle));
}

// K [R | t] applied to a point, without the lens.
struct PinholeParameters {
  Eigen::Matrix<double, 10, 1> x; // fx fy cx cy, rotation vector, translation
  Vec2 project(const Vec3 &p) const {
    const Vec3 c = rotationExp(x.segment<3>(4)) * p + x.segment<3>(7);
    return Vec2(x(0) * c.x() / c.z() + x(2), x(1) * c.y() / c.z() + x(3));
  }
};

// Refines what a direct fit found against the error that counts: pixels.
void refineProjection(PinholeParameters &parameters,
                      const std::vector<Vec3> &objects,
                      const std::vector<Vec2> &images) {
  constexpr int kIterations = 40;
  const auto cost = [&](const PinholeParameters &p) {
    double sum = 0.0;
    for (size_t i = 0; i < objects.size(); ++i)
      sum += (p.project(objects[i]) - images[i]).squaredNorm();
    return sum;
  };
  double lambda = 1e-3;
  double current = cost(parameters);
  for (int iteration = 0; iteration < kIterations; ++iteration) {
    Eigen::Matrix<double, 10, 10> JtJ = Eigen::Matrix<double, 10, 10>::Zero();
    Eigen::Matrix<double, 10, 1> Jtr = Eigen::Matrix<double, 10, 1>::Zero();
    for (size_t i = 0; i < objects.size(); ++i) {
      const Vec2 residual = parameters.project(objects[i]) - images[i];
      Eigen::Matrix<double, 2, 10> J;
      for (int k = 0; k < 10; ++k) {
        PinholeParameters moved = parameters;
        const double step = k < 4 ? 1e-3 : 1e-6;
        moved.x(k) += step;
        J.col(k) =
            (moved.project(objects[i]) - parameters.project(objects[i])) / step;
      }
      JtJ += J.transpose() * J;
      Jtr += J.transpose() * residual;
    }
    Eigen::Matrix<double, 10, 10> damped = JtJ;
    damped.diagonal() += lambda * JtJ.diagonal();
    const Eigen::Matrix<double, 10, 1> delta = damped.ldlt().solve(-Jtr);
    PinholeParameters next = parameters;
    next.x += delta;
    const double nextCost = cost(next);
    if (std::isfinite(nextCost) && nextCost < current) {
      const double gain = current - nextCost;
      parameters = next;
      current = nextCost;
      lambda = std::max(lambda * 0.3, 1e-12);
      if (gain < 1e-12)
        break;
    } else {
      lambda *= 8.0;
      if (lambda > 1e8)
        break;
    }
  }
}

} // namespace

PhRigidSolution phSolveRigid(const std::vector<PhVector3f> &from,
                             const std::vector<PhVector3f> &to) {
  PhRigidSolution solution;
  if (from.size() != to.size() || from.size() < 3) {
    solution.error = "a rigid fit needs at least 3 pairs of points";
    return solution;
  }
  Vec3 fromMean = Vec3::Zero();
  Vec3 toMean = Vec3::Zero();
  for (size_t i = 0; i < from.size(); ++i) {
    fromMean += toVec(from[i]);
    toMean += toVec(to[i]);
  }
  fromMean /= static_cast<double>(from.size());
  toMean /= static_cast<double>(to.size());
  Mat3 covariance = Mat3::Zero();
  for (size_t i = 0; i < from.size(); ++i)
    covariance +=
        (toVec(to[i]) - toMean) * (toVec(from[i]) - fromMean).transpose();
  // Three points in a line leave a turn about the line free.
  Eigen::JacobiSVD<Mat3> svd(covariance);
  if (svd.singularValues()(1) <
      1e-9 * std::max(svd.singularValues()(0), 1e-30)) {
    solution.error = "the points lie on a line";
    return solution;
  }
  const Mat3 R = bestRotation(covariance);
  const Vec3 t = toMean - R * fromMean;
  double sum = 0.0;
  for (size_t i = 0; i < from.size(); ++i)
    sum += (R * toVec(from[i]) + t - toVec(to[i])).squaredNorm();
  solution.rms = std::sqrt(sum / static_cast<double>(from.size()));
  solution.toFromFrom = toPh(poseOf(R, t));
  solution.solved = true;
  return solution;
}

PhProjectionSolution
phSolveProjection(const std::vector<PhVector3f> &objectPoints,
                  const std::vector<PhVector2f> &imagePoints, int width,
                  int height) {
  PhProjectionSolution solution;
  const size_t n = objectPoints.size();
  if (n < 6 || n != imagePoints.size()) {
    solution.error = "the lens and the pose need at least 6 points";
    return solution;
  }
  std::vector<Vec3> objects;
  std::vector<Vec2> images;
  Vec3 objectMean = Vec3::Zero();
  Vec2 imageMean = Vec2::Zero();
  for (size_t i = 0; i < n; ++i) {
    objects.push_back(toVec(objectPoints[i]));
    images.emplace_back(imagePoints[i].x(), imagePoints[i].y());
    objectMean += objects.back();
    imageMean += images.back();
  }
  objectMean /= static_cast<double>(n);
  imageMean /= static_cast<double>(n);

  Mat3 spread = Mat3::Zero();
  double objectScale = 0.0;
  double imageScale = 0.0;
  for (size_t i = 0; i < n; ++i) {
    const Vec3 d = objects[i] - objectMean;
    spread += d * d.transpose();
    objectScale += d.norm();
    imageScale += (images[i] - imageMean).norm();
  }
  Eigen::SelfAdjointEigenSolver<Mat3> shape(spread);
  // Thinner than a hundredth of their extent: a flat set, whatever noise says.
  if (shape.eigenvalues()(0) < 1e-4 * shape.eigenvalues()(2)) {
    solution.error =
        "the points are on one plane: that says nothing of the focal length. "
        "Use points at different depths, or leave the lens as it is";
    return solution;
  }
  objectScale = std::sqrt(3.0) * static_cast<double>(n) / objectScale;
  imageScale = std::sqrt(2.0) * static_cast<double>(n) / imageScale;

  // The matrix itself, by least squares on normalised coordinates: on raw ones
  // pixels (hundreds) and metres (ones) would weigh the fit by their units.
  Eigen::MatrixXd A(2 * n, 12);
  for (size_t i = 0; i < n; ++i) {
    const Eigen::Vector4d X((objects[i] - objectMean).x() * objectScale,
                            (objects[i] - objectMean).y() * objectScale,
                            (objects[i] - objectMean).z() * objectScale, 1.0);
    const Vec2 x = (images[i] - imageMean) * imageScale;
    A.row(2 * i) << X.transpose(), Eigen::RowVector4d::Zero(),
        -x.x() * X.transpose();
    A.row(2 * i + 1) << Eigen::RowVector4d::Zero(), X.transpose(),
        -x.y() * X.transpose();
  }
  Eigen::JacobiSVD<Eigen::MatrixXd> svd(A, Eigen::ComputeFullV);
  const Eigen::Matrix<double, 12, 1> p = svd.matrixV().col(11);
  Eigen::Matrix<double, 3, 4> normalised;
  normalised << p(0), p(1), p(2), p(3), p(4), p(5), p(6), p(7), p(8), p(9),
      p(10), p(11);

  Mat3 denormImage = Mat3::Identity();
  denormImage(0, 0) = denormImage(1, 1) = 1.0 / imageScale;
  denormImage(0, 2) = imageMean.x();
  denormImage(1, 2) = imageMean.y();
  Mat4 normObject = Mat4::Identity();
  normObject.topLeftCorner<3, 3>() *= objectScale;
  normObject.topRightCorner<3, 1>() = -objectScale * objectMean;
  Eigen::Matrix<double, 3, 4> P = denormImage * normalised * normObject;

  // Into K [R | t]. The points are in front of the lens, which fixes the sign
  // the fit left open.
  if (P.leftCols<3>().determinant() < 0.0)
    P = -P;
  Mat3 reverse = Mat3::Zero();
  reverse(0, 2) = reverse(1, 1) = reverse(2, 0) = 1.0;
  Eigen::HouseholderQR<Mat3> qr((reverse * P.leftCols<3>()).transpose());
  const Mat3 qTilde = qr.householderQ();
  const Mat3 rTilde = qr.matrixQR().triangularView<Eigen::Upper>();
  Mat3 K = reverse * rTilde.transpose() * reverse;
  Mat3 R = reverse * qTilde.transpose();
  Mat3 signs = Mat3::Identity();
  for (int i = 0; i < 3; ++i)
    signs(i, i) = K(i, i) < 0.0 ? -1.0 : 1.0;
  K = K * signs;
  R = signs * R;
  if (R.determinant() < 0.0) {
    solution.error = "the points do not fit a camera";
    return solution;
  }
  const double scale = K(2, 2);
  K /= scale;
  const Vec3 t = K.inverse() * P.col(3) / scale;

  PinholeParameters parameters;
  parameters.x << K(0, 0), K(1, 1), K(0, 2), K(1, 2), rotationLog(R), t;
  refineProjection(parameters, objects, images);

  double sum = 0.0;
  bool inFront = true;
  const Mat3 finalR = rotationExp(parameters.x.segment<3>(4));
  const Vec3 finalT = parameters.x.segment<3>(7);
  for (size_t i = 0; i < n; ++i) {
    sum += (parameters.project(objects[i]) - images[i]).squaredNorm();
    inFront = inFront && (finalR * objects[i] + finalT).z() > 0.0;
  }
  if (!inFront || parameters.x(0) <= 0.0 || parameters.x(1) <= 0.0) {
    solution.error = "the points do not fit a camera in front of them";
    return solution;
  }
  solution.rms = std::sqrt(sum / static_cast<double>(n));
  solution.intrinsics.width = width;
  solution.intrinsics.height = height;
  solution.intrinsics.fx = static_cast<float>(parameters.x(0));
  solution.intrinsics.fy = static_cast<float>(parameters.x(1));
  solution.intrinsics.cx = static_cast<float>(parameters.x(2));
  solution.intrinsics.cy = static_cast<float>(parameters.x(3));
  solution.opticalFromObject = toPh(poseOf(finalR, finalT));
  solution.solved = true;
  return solution;
}

PhHandEyeSolution
phSolveHandEye(const std::vector<PhMatrix4f> &baseFromTool,
               const std::vector<PhMatrix4f> &opticalFromObject) {
  PhHandEyeSolution solution;
  const size_t n = baseFromTool.size();
  if (n < 3 || n != opticalFromObject.size()) {
    solution.error = "it takes at least 3 views";
    return solution;
  }
  std::vector<Mat4> A, B;
  for (size_t i = 0; i < n; ++i) {
    A.push_back(toMat(baseFromTool[i]));
    B.push_back(toMat(opticalFromObject[i]));
  }
  // Base <- tool <- optical <- object is the same whichever view it is read in,
  // so between two views: motionOfTool * X = X * motionOfCamera. A rotation's
  // axis in one is that axis turned by X in the other (Park & Martin).
  struct Motion {
    Mat3 Ra;
    Vec3 ta;
    Vec3 tb;
  };
  std::vector<Motion> motions;
  Mat3 covariance = Mat3::Zero();
  constexpr double kFewestRadians = 0.02;
  for (size_t i = 0; i < n; ++i)
    for (size_t j = i + 1; j < n; ++j) {
      const Mat4 a = A[j].inverse() * A[i];
      const Mat4 b = B[j] * B[i].inverse();
      const Vec3 alpha = rotationLog(a.topLeftCorner<3, 3>());
      const Vec3 beta = rotationLog(b.topLeftCorner<3, 3>());
      if (alpha.norm() < kFewestRadians || beta.norm() < kFewestRadians)
        continue;
      covariance += alpha * beta.transpose();
      motions.push_back({a.topLeftCorner<3, 3>(), a.topRightCorner<3, 1>(),
                         b.topRightCorner<3, 1>()});
    }
  Eigen::JacobiSVD<Mat3> axes(covariance);
  if (motions.size() < 2 ||
      axes.singularValues()(1) < 1e-3 * axes.singularValues()(0)) {
    solution.error = "the carrier has to turn about at least two different "
                     "axes between views";
    return solution;
  }
  const Mat3 Rx = bestRotation(covariance);
  Eigen::MatrixXd C(3 * motions.size(), 3);
  Eigen::VectorXd d(3 * motions.size());
  for (size_t m = 0; m < motions.size(); ++m) {
    C.block<3, 3>(3 * m, 0) = motions[m].Ra - Mat3::Identity();
    d.segment<3>(3 * m) = Rx * motions[m].tb - motions[m].ta;
  }
  const Vec3 tx = C.colPivHouseholderQr().solve(d);
  const Mat4 X = poseOf(Rx, tx);

  std::vector<PhMatrix4f> objects;
  for (size_t i = 0; i < n; ++i)
    objects.push_back(toPh(A[i] * X * B[i]));
  const Mat4 Y = toMat(phAveragePose(objects));
  double positions = 0.0, rotations = 0.0;
  for (size_t i = 0; i < n; ++i) {
    const Mat4 each = A[i] * X * B[i];
    positions +=
        (each.topRightCorner<3, 1>() - Y.topRightCorner<3, 1>()).squaredNorm();
    rotations += rotationLog(Y.topLeftCorner<3, 3>().transpose() *
                             each.topLeftCorner<3, 3>())
                     .squaredNorm();
  }
  solution.positionRms = std::sqrt(positions / static_cast<double>(n));
  solution.rotationRms = std::sqrt(rotations / static_cast<double>(n));
  solution.toolFromOptical = toPh(X);
  solution.baseFromObject = toPh(Y);
  solution.solved = true;
  return solution;
}

PhHandEyeRefinement
phRefineHandEye(const PhHandEyeSolution &start,
                const std::vector<PhMatrix4f> &baseFromTool,
                const std::vector<PhCalibrationView> &views,
                const std::vector<PhCameraIntrinsics> &lenses) {
  PhHandEyeRefinement refined;
  refined.solution = start;

  // Through the lens once, here: what is left is a plain pinhole, in doubles,
  // and each corner's error is weighed in that lens's pixels.
  struct Corner {
    size_t view;
    Vec3 object;
    Vec2 seen; // on the plane a metre ahead
    Vec2 pixelsPerUnit;
  };
  std::vector<Corner> corners;
  std::vector<Mat4> carriers;
  for (size_t v = 0; v < views.size(); ++v) {
    carriers.push_back(toMat(baseFromTool[v]));
    const size_t count =
        std::min(views[v].objectPoints.size(), views[v].imagePoints.size());
    for (size_t i = 0; i < count; ++i) {
      const PhVector3f ray = lenses[v].deproject(
          views[v].imagePoints[i].x(), views[v].imagePoints[i].y(), 1.0f);
      corners.push_back({v, toVec(views[v].objectPoints[i]),
                         Vec2(ray.x(), ray.y()),
                         Vec2(lenses[v].fx, lenses[v].fy)});
    }
  }
  if (corners.empty())
    return refined;

  using Vec12 = Eigen::Matrix<double, 12, 1>;
  Mat4 X = toMat(start.toolFromOptical);
  Mat4 Y = toMat(start.baseFromObject);
  const auto moved = [](const Mat4 &pose, const Vec3 &turn, const Vec3 &shift) {
    return Mat4(pose * poseOf(rotationExp(turn), shift));
  };
  const auto errors = [&](const Vec12 &step, Eigen::VectorXd &out) {
    const Mat4 x = moved(X, step.segment<3>(0), step.segment<3>(3));
    const Mat4 y = moved(Y, step.segment<3>(6), step.segment<3>(9));
    std::vector<Mat4> opticalFromObject;
    for (const Mat4 &carrier : carriers)
      opticalFromObject.push_back((carrier * x).inverse() * y);
    for (size_t i = 0; i < corners.size(); ++i) {
      const Corner &corner = corners[i];
      const Vec3 c =
          opticalFromObject[corner.view].topLeftCorner<3, 3>() * corner.object +
          opticalFromObject[corner.view].topRightCorner<3, 1>();
      out(2 * i) = (c.x() / c.z() - corner.seen.x()) * corner.pixelsPerUnit.x();
      out(2 * i + 1) =
          (c.y() / c.z() - corner.seen.y()) * corner.pixelsPerUnit.y();
    }
  };

  const Eigen::Index size = static_cast<Eigen::Index>(2 * corners.size());
  Eigen::VectorXd current(size), next(size);
  errors(Vec12::Zero(), current);
  double damping = 1e-3;
  constexpr int kIterations = 40;
  constexpr double kNudge = 1e-6;
  Eigen::MatrixXd J(size, 12);
  for (int iteration = 0; iteration < kIterations; ++iteration) {
    for (int p = 0; p < 12; ++p) {
      Vec12 step = Vec12::Zero();
      step(p) = kNudge;
      errors(step, next);
      J.col(p) = (next - current) / kNudge;
    }
    const Eigen::Matrix<double, 12, 12> normal = J.transpose() * J;
    const Vec12 gradient = J.transpose() * current;
    bool improved = false;
    while (damping < 1e8) {
      Eigen::Matrix<double, 12, 12> damped = normal;
      damped.diagonal() += damping * normal.diagonal();
      const Vec12 step = damped.ldlt().solve(-gradient);
      errors(step, next);
      if (next.allFinite() && next.squaredNorm() < current.squaredNorm()) {
        X = moved(X, step.segment<3>(0), step.segment<3>(3));
        Y = moved(Y, step.segment<3>(6), step.segment<3>(9));
        const double before = current.squaredNorm();
        errors(Vec12::Zero(), current);
        damping = std::max(damping * 0.3, 1e-9);
        improved = before - current.squaredNorm() > 1e-9 * before;
        break;
      }
      damping *= 4.0;
    }
    if (!improved)
      break;
  }
  refined.solution.toolFromOptical = toPh(X);
  refined.solution.baseFromObject = toPh(Y);
  refined.rms =
      std::sqrt(current.squaredNorm() / static_cast<double>(corners.size()));
  return refined;
}

PhZoomStopSolution phSolveZoomStop(const PhCalibrationView &view,
                                   const PhMatrix4f &opticalFromObject,
                                   const PhCameraIntrinsics &previous,
                                   float previousShift) {
  PhZoomStopSolution solution;
  if (previous.distortion != PhLensDistortion::None &&
      previous.distortion != PhLensDistortion::BrownConrady) {
    solution.error = "only a lens with the Brown-Conrady model can be swept";
    return solution;
  }
  const size_t n = std::min(view.objectPoints.size(), view.imagePoints.size());
  if (n < 6) {
    solution.error = "it takes at least 6 corners";
    return solution;
  }
  const Mat4 pose = toMat(opticalFromObject);
  const Mat3 R = pose.topLeftCorner<3, 3>();
  const Vec3 t = pose.topRightCorner<3, 1>();
  const double aspect = previous.fy / previous.fx;
  const double width = previous.width;
  const double height = previous.height;

  // ln f, cx, cy, slide, k1, k2. The logarithm: a zoom moves f by ratios, and
  // the steps are then of a like size at either end.
  using Params = Eigen::Matrix<double, 6, 1>;
  std::vector<Vec3> objects;
  std::vector<Vec2> images;
  for (size_t i = 0; i < n; ++i) {
    objects.push_back(R * toVec(view.objectPoints[i]) + t);
    images.emplace_back(view.imagePoints[i].x(), view.imagePoints[i].y());
  }
  const auto project = [&](const Params &p, const Vec3 &inCamera) {
    const double z = inCamera.z() - p(3);
    const double x = inCamera.x() / z;
    const double y = inCamera.y() / z;
    const double r2 = x * x + y * y;
    const double bend = 1.0 + r2 * (p(4) + r2 * p(5));
    const double f = std::exp(p(0));
    return Vec2(f * x * bend + p(1), f * aspect * y * bend + p(2));
  };
  const auto errors = [&](const Params &p, Eigen::VectorXd &out) {
    for (size_t i = 0; i < n; ++i)
      out.segment<2>(2 * static_cast<Eigen::Index>(i)) =
          project(p, objects[i]) - images[i];
  };

  Params p;
  const double k1 = previous.distortion == PhLensDistortion::BrownConrady
                        ? previous.coeffs[0]
                        : 0.0;
  const double k2 = previous.distortion == PhLensDistortion::BrownConrady
                        ? previous.coeffs[1]
                        : 0.0;
  p << 0.0, 0.0, 0.0, previousShift, k1, k2;
  // First the three that are linear, with the rest held: from wherever this
  // stop is, however far from the last.
  {
    Eigen::MatrixXd A(2 * n, 3);
    Eigen::VectorXd b(2 * n);
    for (size_t i = 0; i < n; ++i) {
      const Vec3 &c = objects[i];
      const double z = c.z() - p(3);
      const double x = c.x() / z;
      const double y = c.y() / z;
      const double r2 = x * x + y * y;
      const double bend = 1.0 + r2 * (k1 + r2 * k2);
      const auto row = static_cast<Eigen::Index>(i);
      A.row(2 * row) << x * bend, 1.0, 0.0;
      A.row(2 * row + 1) << aspect * y * bend, 0.0, 1.0;
      b(2 * row) = images[i].x();
      b(2 * row + 1) = images[i].y();
    }
    const Vec3 linear = A.colPivHouseholderQr().solve(b);
    if (!(linear.x() > 0.0)) {
      solution.error = "these corners do not fit a lens at this place";
      return solution;
    }
    p(0) = std::log(linear.x());
    p(1) = linear.y();
    p(2) = linear.z();
  }

  // Nothing to read the bending from unless the corners reach out from the
  // middle.
  double reach = 0.0;
  for (const Vec2 &image : images)
    reach = std::max(reach, std::hypot(image.x() - p(1), image.y() - p(2)));
  constexpr double kLeastReach = 0.4;
  solution.bendHeld = reach < kLeastReach * 0.5 * std::hypot(width, height);

  const auto fit = [&](const std::array<bool, 6> &free) {
    const auto size = static_cast<Eigen::Index>(2 * n);
    Eigen::VectorXd current(size), next(size);
    errors(p, current);
    double damping = 1e-3;
    constexpr int kIterations = 60;
    Eigen::MatrixXd J = Eigen::MatrixXd::Zero(size, 6);
    for (int iteration = 0; iteration < kIterations; ++iteration) {
      for (int c = 0; c < 6; ++c) {
        if (!free[c]) {
          J.col(c).setZero();
          continue;
        }
        Params nudged = p;
        const double h = c == 1 || c == 2 ? 1e-3 : 1e-6;
        nudged(c) += h;
        errors(nudged, next);
        J.col(c) = (next - current) / h;
      }
      Eigen::Matrix<double, 6, 6> normal = J.transpose() * J;
      const Params gradient = J.transpose() * current;
      bool improved = false;
      while (damping < 1e10) {
        Eigen::Matrix<double, 6, 6> damped = normal;
        for (int c = 0; c < 6; ++c)
          damped(c, c) = free[c] ? normal(c, c) * (1.0 + damping) + 1e-12 : 1.0;
        Params step = damped.ldlt().solve(-gradient);
        for (int c = 0; c < 6; ++c)
          if (!free[c])
            step(c) = 0.0;
        const Params trial = p + step;
        errors(trial, next);
        if (next.allFinite() && next.squaredNorm() < current.squaredNorm()) {
          const double before = current.squaredNorm();
          p = trial;
          current = next;
          damping = std::max(damping * 0.3, 1e-9);
          improved = before - current.squaredNorm() > 1e-10 * before;
          break;
        }
        damping *= 4.0;
      }
      if (!improved)
        break;
    }
    return J;
  };

  std::array<bool, 6> free = {
      true, true, true, true, !solution.bendHeld, !solution.bendHeld};
  const Params start = p;
  Eigen::MatrixXd J = fit(free);
  // How well the view says the slide. A corner read to a third of a pixel, as a
  // board's are; a nearer board and a longer lens differ only by the depth
  // across the board, which at the long end is next to nothing in the picture.
  {
    constexpr double kCornerPixels = 0.3;
    constexpr double kMostSlideDoubt = 0.02; // metres
    Eigen::MatrixXd active(2 * n, 0);
    Eigen::Index slideColumn = -1;
    for (int c = 0; c < 6; ++c)
      if (free[c]) {
        active.conservativeResize(Eigen::NoChange, active.cols() + 1);
        active.col(active.cols() - 1) = J.col(c);
        if (c == 3)
          slideColumn = active.cols() - 1;
      }
    const Eigen::MatrixXd normal = active.transpose() * active;
    const Eigen::MatrixXd inverse =
        normal.completeOrthogonalDecomposition().pseudoInverse();
    const double doubt =
        kCornerPixels *
        std::sqrt(std::max(inverse(slideColumn, slideColumn), 0.0));
    if (doubt > kMostSlideDoubt) {
      solution.nodalHeld = true;
      p = start;
      p(3) = previousShift;
      free[3] = false;
      J = fit(free);
    }
  }

  Eigen::VectorXd finalErrors(static_cast<Eigen::Index>(2 * n));
  errors(p, finalErrors);
  solution.rms = std::sqrt(finalErrors.squaredNorm() / static_cast<double>(n));
  constexpr double kMostRms = 2.0;
  if (solution.rms > kMostRms) {
    solution.error =
        std::format("the corners land {:.1f} px off: did the camera "
                    "or the board move?",
                    solution.rms);
    return solution;
  }
  // ⚠️ A camera that turned does not show in that number: a small turn at a
  // narrow angle is a shift of the picture, which the centre takes up without
  // complaint (1.7 degrees leaves 0.8 px). What it does show as is the axis
  // jumping between stops, by more than a lens's own wander: its elements tilt
  // by a fraction of this over a whole zoom.
  constexpr double kMostAxisTurn = 0.012; // radians between neighbouring stops
  const double axisX = (p(1) - 0.5 * width) / std::exp(p(0));
  const double axisY = (p(2) - 0.5 * height) / (std::exp(p(0)) * aspect);
  const double wasX = (previous.cx - 0.5 * width) / previous.fx;
  const double wasY = (previous.cy - 0.5 * height) / previous.fy;
  if (std::hypot(axisX - wasX, axisY - wasY) > kMostAxisTurn) {
    solution.error = std::format(
        "the axis jumped {:.1f} degrees from the last stop: did the camera or "
        "the board move?",
        std::hypot(axisX - wasX, axisY - wasY) * 57.29578);
    return solution;
  }
  solution.intrinsics = previous;
  solution.intrinsics.distortion = PhLensDistortion::BrownConrady;
  solution.intrinsics.fx = static_cast<float>(std::exp(p(0)));
  solution.intrinsics.fy = static_cast<float>(std::exp(p(0)) * aspect);
  solution.intrinsics.cx = static_cast<float>(p(1));
  solution.intrinsics.cy = static_cast<float>(p(2));
  solution.intrinsics.coeffs.fill(0.0f);
  solution.intrinsics.coeffs[0] = static_cast<float>(p(4));
  solution.intrinsics.coeffs[1] = static_cast<float>(p(5));
  solution.nodalShift = static_cast<float>(p(3));
  solution.solved = true;
  return solution;
}

PhPlaneFit phFitPlane(const std::vector<PhVector3f> &points, float tolerance) {
  PhPlaneFit fit;
  if (points.size() < 3)
    return fit;
  std::mt19937 random(5489u); // the same answer every time
  std::uniform_int_distribution<size_t> pick(0, points.size() - 1);
  constexpr int kTries = 300;
  size_t best = 0;
  Vec3 bestNormal = Vec3::UnitZ();
  double bestDistance = 0.0;
  for (int attempt = 0; attempt < kTries; ++attempt) {
    const Vec3 a = toVec(points[pick(random)]);
    const Vec3 b = toVec(points[pick(random)]);
    const Vec3 c = toVec(points[pick(random)]);
    const Vec3 cross = (b - a).cross(c - a);
    if (cross.norm() < 1e-9)
      continue;
    const Vec3 normal = cross.normalized();
    const double distance = normal.dot(a);
    size_t count = 0;
    for (const PhVector3f &p : points)
      count += std::abs(normal.dot(toVec(p)) - distance) <= tolerance;
    if (count > best) {
      best = count;
      bestNormal = normal;
      bestDistance = distance;
    }
  }
  if (best < 3)
    return fit;
  // Through all of those it found, twice: the better plane takes in a few more.
  for (int round = 0; round < 2; ++round) {
    Vec3 mean = Vec3::Zero();
    size_t count = 0;
    for (const PhVector3f &p : points)
      if (std::abs(bestNormal.dot(toVec(p)) - bestDistance) <= tolerance) {
        mean += toVec(p);
        ++count;
      }
    if (count < 3)
      break;
    mean /= static_cast<double>(count);
    Mat3 spread = Mat3::Zero();
    for (const PhVector3f &p : points)
      if (std::abs(bestNormal.dot(toVec(p)) - bestDistance) <= tolerance) {
        const Vec3 d = toVec(p) - mean;
        spread += d * d.transpose();
      }
    Eigen::SelfAdjointEigenSolver<Mat3> eigen(spread);
    Vec3 normal = eigen.eigenvectors().col(0);
    if (normal.dot(bestNormal) < 0.0)
      normal = -normal;
    bestNormal = normal;
    bestDistance = normal.dot(mean);
  }
  double sum = 0.0;
  size_t count = 0;
  for (const PhVector3f &p : points) {
    const double off = bestNormal.dot(toVec(p)) - bestDistance;
    if (std::abs(off) <= tolerance) {
      sum += off * off;
      ++count;
    }
  }
  // The normal towards the sensor: the origin is where it measures from.
  if (bestDistance > 0.0) {
    bestNormal = -bestNormal;
    bestDistance = -bestDistance;
  }
  fit.found = true;
  fit.plane.normal = PhVector3f(static_cast<float>(bestNormal.x()),
                                static_cast<float>(bestNormal.y()),
                                static_cast<float>(bestNormal.z()));
  fit.plane.distance = static_cast<float>(bestDistance);
  fit.inliers = count;
  fit.rms = count ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
  return fit;
}

PhRigidSolution phSolveFromPlanes(const std::vector<PhPlane> &a,
                                  const std::vector<PhPlane> &b) {
  PhRigidSolution solution;
  if (a.size() != b.size() || a.size() < 3) {
    solution.error = "it takes at least 3 views of the plane";
    return solution;
  }
  Mat3 covariance = Mat3::Zero();
  std::vector<Vec3> na, nb;
  std::vector<double> da, db;
  for (size_t i = 0; i < a.size(); ++i) {
    na.push_back(toVec(a[i].normal).normalized());
    nb.push_back(toVec(b[i].normal).normalized());
    da.push_back(a[i].distance);
    db.push_back(b[i].distance);
    // Either side of a plane is the same plane: both towards their sensor,
    // which the two sensors share, as near as they are to each other.
    if (da.back() > 0.0) {
      na.back() = -na.back();
      da.back() = -da.back();
    }
    if (db.back() > 0.0) {
      nb.back() = -nb.back();
      db.back() = -db.back();
    }
    covariance += na.back() * nb.back().transpose();
  }
  Eigen::JacobiSVD<Mat3> axes(covariance);
  if (axes.singularValues()(2) < 0.02) {
    solution.error = "the plane has to face at least three different ways: "
                     "tilt it up and down as well as side to side";
    return solution;
  }
  const Mat3 R = bestRotation(covariance);
  // A point x in b is R x + t in a: dot(na, t) = da - db.
  Eigen::MatrixXd C(a.size(), 3);
  Eigen::VectorXd d(a.size());
  for (size_t i = 0; i < a.size(); ++i) {
    C.row(i) = na[i].transpose();
    d(i) = da[i] - db[i];
  }
  const Vec3 t = C.colPivHouseholderQr().solve(d);
  solution.rms = (C * t - d).norm() / std::sqrt(static_cast<double>(a.size()));
  solution.toFromFrom = toPh(poseOf(R, t));
  solution.solved = true;
  return solution;
}

PhPlane phBoardPlane(const PhMatrix4f &opticalFromBoard) {
  const Mat4 pose = toMat(opticalFromBoard);
  Vec3 normal = pose.block<3, 1>(0, 2);
  double distance = normal.dot(pose.topRightCorner<3, 1>());
  if (distance > 0.0) {
    normal = -normal;
    distance = -distance;
  }
  PhPlane plane;
  plane.normal =
      PhVector3f(static_cast<float>(normal.x()), static_cast<float>(normal.y()),
                 static_cast<float>(normal.z()));
  plane.distance = static_cast<float>(distance);
  return plane;
}

bool phPixelOnPlane(const PhCameraIntrinsics &intrinsics,
                    const PhMatrix4f &opticalFromPlane, float u, float v,
                    PhVector3f &onPlane) {
  const PhVector3f ray = intrinsics.deproject(u, v, 1.0f);
  const Mat4 planeFromOptical = toMat(opticalFromPlane).inverse();
  const Vec3 origin = planeFromOptical.topRightCorner<3, 1>();
  const Vec3 direction = planeFromOptical.topLeftCorner<3, 3>() * toVec(ray);
  if (std::abs(direction.z()) < 1e-9)
    return false;
  const double along = -origin.z() / direction.z();
  if (along <= 0.0)
    return false;
  const Vec3 point = origin + along * direction;
  onPlane = PhVector3f(static_cast<float>(point.x()),
                       static_cast<float>(point.y()), 0.0f);
  return true;
}

PhMatrix4f phAveragePose(const std::vector<PhMatrix4f> &poses) {
  if (poses.empty())
    return PhMatrix4f::Identity();
  Mat3 sum = Mat3::Zero();
  Vec3 position = Vec3::Zero();
  for (const PhMatrix4f &pose : poses) {
    const Mat4 m = toMat(pose);
    sum += m.topLeftCorner<3, 3>();
    position += m.topRightCorner<3, 1>();
  }
  return toPh(
      poseOf(bestRotation(sum), position / static_cast<double>(poses.size())));
}

PhProjectionSolution
phSolveProjectionAllowingStrays(const std::vector<PhVector3f> &objectPoints,
                                const std::vector<PhVector2f> &imagePoints,
                                int width, int height, float tolerance,
                                int attempts) {
  constexpr size_t kSubset = 14;
  const size_t count = objectPoints.size();
  if (count < kSubset || count != imagePoints.size())
    return phSolveProjection(objectPoints, imagePoints, width, height);
  const auto within = [&](const PhProjectionSolution &tried,
                          std::vector<uint8_t> &agreeing) {
    agreeing.assign(count, 0);
    size_t total = 0;
    for (size_t i = 0; i < count; ++i) {
      const PhVector3f &p = objectPoints[i];
      const PhVector4f seen(tried.opticalFromObject *
                            PhVector4f(p.x(), p.y(), p.z(), 1.0f));
      if (seen.z() <= 0.0f)
        continue;
      const PhVector2f pixel =
          tried.intrinsics.project(PhVector3f(seen.x(), seen.y(), seen.z()));
      if (std::hypot(pixel.x() - imagePoints[i].x(),
                     pixel.y() - imagePoints[i].y()) <= tolerance) {
        agreeing[i] = 1;
        ++total;
      }
    }
    return total;
  };
  std::mt19937 random(0x5eed);
  std::uniform_int_distribution<size_t> pick(0, count - 1);
  std::vector<uint8_t> best;
  std::vector<uint8_t> agreeing;
  size_t bestTotal = 0;
  PhProjectionSolution lastError;
  for (int attempt = 0; attempt < attempts; ++attempt) {
    std::vector<PhVector3f> someObjects;
    std::vector<PhVector2f> someImages;
    for (size_t i = 0; i < kSubset; ++i) {
      const size_t at = pick(random);
      someObjects.push_back(objectPoints[at]);
      someImages.push_back(imagePoints[at]);
    }
    const PhProjectionSolution tried =
        phSolveProjection(someObjects, someImages, width, height);
    if (!tried.solved) {
      lastError = tried;
      continue;
    }
    const size_t total = within(tried, agreeing);
    if (total > bestTotal) {
      bestTotal = total;
      best = agreeing;
      if (bestTotal * 100 >= count * 95)
        break;
    }
  }
  if (bestTotal < kSubset) {
    if (lastError.error.empty())
      lastError.error = "no lens fits enough of the points";
    return lastError;
  }
  std::vector<PhVector3f> objects;
  std::vector<PhVector2f> images;
  for (size_t i = 0; i < count; ++i)
    if (best[i]) {
      objects.push_back(objectPoints[i]);
      images.push_back(imagePoints[i]);
    }
  return phSolveProjection(objects, images, width, height);
}

PhCameraGroupSolution
phSolveCameraGroup(const std::vector<PhCameraIntrinsics> &lenses,
                   const std::vector<std::vector<PhCalibrationView>> &views,
                   const std::vector<std::vector<PhMatrix4f>> &poses) {
  PhCameraGroupSolution solution;
  const size_t cameras = lenses.size();
  if (cameras < 2) {
    solution.error = "two cameras at least";
    return solution;
  }
  for (size_t c = 0; c < cameras; ++c)
    if (!lenses[c].isValid()) {
      solution.error = std::format("camera {}'s lens is not known", c + 1);
      return solution;
    }
  const size_t places = views.size();
  const auto saw = [&](size_t v, size_t c) {
    return c < views[v].size() && views[v][c].objectPoints.size() >= 4 &&
           v < poses.size() && c < poses[v].size();
  };

  // Joined through whoever saw what: a camera's place from each view it
  // shared with one already placed.
  std::vector<Mat4> fromFirst(cameras, Mat4::Identity());
  std::vector<bool> placed(cameras, false);
  placed[0] = true;
  for (bool progress = true; progress;) {
    progress = false;
    for (size_t c = 1; c < cameras; ++c) {
      if (placed[c])
        continue;
      std::vector<PhMatrix4f> found;
      for (size_t v = 0; v < places; ++v) {
        if (!saw(v, c))
          continue;
        for (size_t k = 0; k < cameras; ++k)
          if (placed[k] && saw(v, k))
            found.push_back(toPh(toMat(poses[v][c]) *
                                 toMat(poses[v][k]).inverse() * fromFirst[k]));
      }
      if (!found.empty()) {
        fromFirst[c] = toMat(phAveragePose(found));
        placed[c] = true;
        progress = true;
      }
    }
  }
  for (size_t c = 1; c < cameras; ++c)
    if (!placed[c]) {
      solution.error = std::format(
          "camera {} never saw the board at a place another camera did", c + 1);
      return solution;
    }

  // The board at each place, from every camera that saw it there.
  std::vector<Mat4> boards(places, Mat4::Identity());
  std::vector<bool> seenAt(places, false);
  for (size_t v = 0; v < places; ++v) {
    std::vector<PhMatrix4f> found;
    for (size_t c = 0; c < cameras; ++c)
      if (saw(v, c))
        found.push_back(toPh(fromFirst[c].inverse() * toMat(poses[v][c])));
    if (!found.empty()) {
      boards[v] = toMat(phAveragePose(found));
      seenAt[v] = true;
    }
  }

  // Through each lens once: a plain pinhole is left, weighed in that lens's
  // pixels.
  struct Block {
    size_t view;
    size_t camera;
    std::vector<Vec3> objects;
    std::vector<Vec2> seen;
    Vec2 pixelsPerUnit;
  };
  std::vector<Block> blocks;
  for (size_t v = 0; v < places; ++v)
    for (size_t c = 0; c < cameras; ++c) {
      if (!saw(v, c) || !seenAt[v])
        continue;
      Block block{v, c, {}, {}, Vec2(lenses[c].fx, lenses[c].fy)};
      const auto &view = views[v][c];
      const size_t count =
          std::min(view.objectPoints.size(), view.imagePoints.size());
      for (size_t i = 0; i < count; ++i) {
        const PhVector3f ray = lenses[c].deproject(
            view.imagePoints[i].x(), view.imagePoints[i].y(), 1.0f);
        block.objects.push_back(toVec(view.objectPoints[i]));
        block.seen.emplace_back(ray.x(), ray.y());
      }
      blocks.push_back(std::move(block));
    }

  // Parameters: a turn and a shift for each camera but the first, then for
  // each place, applied on the right of what is there.
  using Vec6 = Eigen::Matrix<double, 6, 1>;
  const auto moved = [](const Mat4 &pose, const Vec6 &step) {
    return Mat4(pose *
                poseOf(rotationExp(step.head<3>()), Vec3(step.tail<3>())));
  };
  const Eigen::Index cameraParameters =
      static_cast<Eigen::Index>(6 * (cameras - 1));
  const Eigen::Index size =
      cameraParameters + static_cast<Eigen::Index>(6 * places);
  const auto cameraAt = [&](size_t c) {
    return static_cast<Eigen::Index>(6 * (c - 1));
  };
  const auto placeAt = [&](size_t v) {
    return cameraParameters + static_cast<Eigen::Index>(6 * v);
  };
  const auto errorsOf = [](const Block &block, const Mat4 &camera,
                           const Mat4 &board, Eigen::VectorXd &out) {
    const Mat4 seenFromCamera = camera * board;
    out.resize(static_cast<Eigen::Index>(2 * block.objects.size()));
    for (size_t i = 0; i < block.objects.size(); ++i) {
      const Vec3 p = seenFromCamera.topLeftCorner<3, 3>() * block.objects[i] +
                     seenFromCamera.topRightCorner<3, 1>();
      const Eigen::Index at = static_cast<Eigen::Index>(2 * i);
      out(at) = (p.x() / p.z() - block.seen[i].x()) * block.pixelsPerUnit.x();
      out(at + 1) =
          (p.y() / p.z() - block.seen[i].y()) * block.pixelsPerUnit.y();
    }
  };
  const auto totalCost = [&](const std::vector<Mat4> &cams,
                             const std::vector<Mat4> &bds) {
    double sum = 0.0;
    Eigen::VectorXd e;
    for (const Block &block : blocks) {
      errorsOf(block, cams[block.camera], bds[block.view], e);
      sum += e.allFinite() ? e.squaredNorm() : 1e30;
    }
    return sum;
  };

  constexpr int kIterations = 60;
  constexpr double kNudge = 1e-6;
  double damping = 1e-3;
  double cost = totalCost(fromFirst, boards);
  for (int iteration = 0; iteration < kIterations; ++iteration) {
    Eigen::MatrixXd normal = Eigen::MatrixXd::Zero(size, size);
    Eigen::VectorXd gradient = Eigen::VectorXd::Zero(size);
    Eigen::VectorXd base, nudged;
    for (const Block &block : blocks) {
      errorsOf(block, fromFirst[block.camera], boards[block.view], base);
      const bool movesCamera = block.camera > 0;
      Eigen::MatrixXd J(base.size(), movesCamera ? 12 : 6);
      for (int p = 0; p < 6; ++p) {
        Vec6 step = Vec6::Zero();
        step(p) = kNudge;
        errorsOf(block, fromFirst[block.camera],
                 moved(boards[block.view], step), nudged);
        J.col(p) = (nudged - base) / kNudge;
        if (movesCamera) {
          errorsOf(block, moved(fromFirst[block.camera], step),
                   boards[block.view], nudged);
          J.col(6 + p) = (nudged - base) / kNudge;
        }
      }
      const Eigen::MatrixXd JtJ = J.transpose() * J;
      const Eigen::VectorXd Jtr = J.transpose() * base;
      const Eigen::Index v = placeAt(block.view);
      normal.block<6, 6>(v, v) += JtJ.topLeftCorner<6, 6>();
      gradient.segment<6>(v) += Jtr.head<6>();
      if (movesCamera) {
        const Eigen::Index c = cameraAt(block.camera);
        normal.block<6, 6>(c, c) += JtJ.bottomRightCorner<6, 6>();
        normal.block<6, 6>(v, c) += JtJ.topRightCorner<6, 6>();
        normal.block<6, 6>(c, v) += JtJ.bottomLeftCorner<6, 6>();
        gradient.segment<6>(c) += Jtr.tail<6>();
      }
    }
    // A place no block reaches has nothing to say; hold it where it is.
    for (Eigen::Index i = 0; i < size; ++i)
      if (normal(i, i) == 0.0)
        normal(i, i) = 1.0;
    bool improved = false;
    while (damping < 1e8) {
      Eigen::MatrixXd damped = normal;
      damped.diagonal() += damping * normal.diagonal();
      const Eigen::VectorXd step = damped.ldlt().solve(-gradient);
      std::vector<Mat4> cams = fromFirst;
      std::vector<Mat4> bds = boards;
      for (size_t c = 1; c < cameras; ++c)
        cams[c] = moved(cams[c], step.segment<6>(cameraAt(c)));
      for (size_t v = 0; v < places; ++v)
        bds[v] = moved(bds[v], step.segment<6>(placeAt(v)));
      const double next = totalCost(cams, bds);
      if (std::isfinite(next) && next < cost) {
        improved = cost - next > 1e-12 * cost;
        fromFirst = std::move(cams);
        boards = std::move(bds);
        cost = next;
        damping = std::max(damping * 0.3, 1e-9);
        break;
      }
      damping *= 4.0;
    }
    if (!improved)
      break;
  }

  solution.cameraRms.assign(cameras, 0.0);
  solution.viewRms.assign(places, 0.0);
  std::vector<size_t> cameraCount(cameras, 0), viewCount(places, 0);
  size_t total = 0;
  double sum = 0.0;
  Eigen::VectorXd e;
  for (const Block &block : blocks) {
    errorsOf(block, fromFirst[block.camera], boards[block.view], e);
    const double squared = e.squaredNorm();
    sum += squared;
    total += block.objects.size();
    solution.cameraRms[block.camera] += squared;
    cameraCount[block.camera] += block.objects.size();
    solution.viewRms[block.view] += squared;
    viewCount[block.view] += block.objects.size();
  }
  for (size_t c = 0; c < cameras; ++c)
    solution.cameraRms[c] =
        cameraCount[c] ? std::sqrt(solution.cameraRms[c] / cameraCount[c]) : 0;
  for (size_t v = 0; v < places; ++v)
    solution.viewRms[v] =
        viewCount[v] ? std::sqrt(solution.viewRms[v] / viewCount[v]) : 0;
  solution.rms = total ? std::sqrt(sum / static_cast<double>(total)) : 0.0;
  for (const Mat4 &pose : fromFirst)
    solution.fromFirst.push_back(toPh(pose));
  for (const Mat4 &pose : boards)
    solution.boards.push_back(toPh(pose));
  solution.solved = true;
  return solution;
}
