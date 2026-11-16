#include "cv/PhFaceAnalysis.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhImagePainter.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

#include <Eigen/Geometry>

namespace {

PhVector2f mean(const std::vector<PhVector2f> &points, int from, int to) {
  PhVector2f sum = PhVector2f::Zero();
  for (int i = from; i <= to; ++i)
    sum += points[static_cast<size_t>(i)];
  return sum / static_cast<float>(to - from + 1);
}

float clamp01(float value) { return std::clamp(value, 0.0f, 1.0f); }

// An average adult face, in metres, in the frame of a head facing the camera
// squarely: x towards the picture's right (the face's left), y down, z away
// from the camera, the tip of the nose at the origin. The classic six points
// (OpenCV's head pose tutorials) scaled to an eye span of 9 cm, and the eyes'
// centres beside them.
const PhVector3f kNoseTip(0.0f, 0.0f, 0.0f);
const PhVector3f kChin(0.0f, 0.066f, 0.013f);
const PhVector3f kRightEyeOuter(-0.045f, -0.034f, 0.027f);
const PhVector3f kLeftEyeOuter(0.045f, -0.034f, 0.027f);
const PhVector3f kRightEye(-0.032f, -0.034f, 0.024f);
const PhVector3f kLeftEye(0.032f, -0.034f, 0.024f);
const PhVector3f kRightMouth(-0.030f, 0.030f, 0.025f);
const PhVector3f kLeftMouth(0.030f, 0.030f, 0.025f);

// Points to fit for a face, the model's and the picture's.
bool correspondences(const PhFace &face, std::vector<PhVector3f> &model,
                     std::vector<PhVector2f> &seen) {
  model.clear();
  seen.clear();
  if (face.layout == PhFaceLandmarks::Ibug68 && face.landmarks.size() == 68) {
    const auto &p = face.landmarks;
    model = {kNoseTip,      kChin,       kRightEyeOuter,
             kLeftEyeOuter, kRightMouth, kLeftMouth};
    seen = {p[30], p[8], p[36], p[45], p[48], p[54]};
    return true;
  }
  if (const auto five = phFacePoints5(face)) {
    model = {kRightEye, kLeftEye, kNoseTip, kRightMouth, kLeftMouth};
    seen.assign(five->begin(), five->end());
    return true;
  }
  return false;
}

using Vector6d = Eigen::Matrix<double, 6, 1>;

Eigen::Vector3d toEigen(const PhVector3f &v) {
  return Eigen::Vector3d(v.x(), v.y(), v.z());
}

PhVector3f fromEigen(const Eigen::Vector3d &v) {
  return PhVector3f(static_cast<float>(v.x()), static_cast<float>(v.y()),
                    static_cast<float>(v.z()));
}

PhQuaternionf fromEigen(const Eigen::Quaternionf &q) {
  return PhQuaternionf(q.w(), q.x(), q.y(), q.z());
}

Eigen::Matrix3f toEigen(const PhQuaternionf &q) {
  return Eigen::Quaternionf(q.w(), q.x(), q.y(), q.z()).toRotationMatrix();
}

Eigen::Matrix3d rotationOf(const Eigen::Vector3d &turn) {
  const double angle = turn.norm();
  if (angle < 1e-12)
    return Eigen::Matrix3d::Identity();
  return Eigen::AngleAxisd(angle, turn / angle).toRotationMatrix();
}

// The picture's points less where the model would put them at `pose` (a turn
// as a rotation vector, then where it is).
Eigen::VectorXd residuals(const Vector6d &pose,
                          const std::vector<PhVector3f> &model,
                          const std::vector<PhVector2f> &seen,
                          const PhCameraIntrinsics &lens) {
  const Eigen::Matrix3d turn = rotationOf(pose.head<3>());
  const Eigen::Vector3d at = pose.tail<3>();
  Eigen::VectorXd out(static_cast<Eigen::Index>(model.size() * 2));
  for (size_t i = 0; i < model.size(); ++i) {
    const Eigen::Vector3d point = turn * toEigen(model[i]) + at;
    const PhVector2f pixel = point.z() > 1e-6 ? lens.project(fromEigen(point))
                                              : PhVector2f(1e6f, 1e6f);
    out(static_cast<Eigen::Index>(2 * i)) = pixel.x() - seen[i].x();
    out(static_cast<Eigen::Index>(2 * i + 1)) = pixel.y() - seen[i].y();
  }
  return out;
}

} // namespace

std::optional<std::array<PhVector2f, 5>> phFacePoints5(const PhFace &face) {
  const auto &p = face.landmarks;
  if (face.layout == PhFaceLandmarks::Points5 && p.size() == 5)
    return std::array<PhVector2f, 5>{p[0], p[1], p[2], p[3], p[4]};
  if (face.layout == PhFaceLandmarks::Ibug68 && p.size() == 68)
    return std::array<PhVector2f, 5>{mean(p, 36, 41), mean(p, 42, 47), p[30],
                                     p[48], p[54]};
  return std::nullopt;
}

std::optional<std::array<PhVector2f, 2>> phFaceEyes(const PhFace &face) {
  const auto &p = face.landmarks;
  if (face.layout == PhFaceLandmarks::EyeCorners5 && p.size() == 5)
    return std::array<PhVector2f, 2>{mean(p, 0, 1), mean(p, 2, 3)};
  if (const auto five = phFacePoints5(face))
    return std::array<PhVector2f, 2>{(*five)[0], (*five)[1]};
  return std::nullopt;
}

std::optional<PhFaceMeasures> phFaceMeasures(const PhFace &face) {
  if (face.layout != PhFaceLandmarks::Ibug68 || face.landmarks.size() != 68)
    return std::nullopt;
  const auto &p = face.landmarks;
  const PhVector2f rightEye = mean(p, 36, 41);
  const PhVector2f leftEye = mean(p, 42, 47);
  const PhVector2f across = leftEye - rightEye;
  const float span = across.norm();
  if (span < 1.0f)
    return std::nullopt;
  // Down the face, square to the eyes: a head tilted aside reads the same.
  const PhVector2f unit = across / span;
  const PhVector2f down(-unit.y(), unit.x());
  const auto height = [&](const PhVector2f &from, const PhVector2f &to) {
    return (to - from).dot(down) / span; // how far `to` is below `from`
  };
  const auto openness = [&](int corner, int upper1, int upper2, int lower2,
                            int lower1, int otherCorner) {
    const float width = (p[otherCorner] - p[corner]).norm();
    if (width < 1e-3f)
      return 0.0f;
    return ((p[lower1] - p[upper1]).norm() + (p[lower2] - p[upper2]).norm()) /
           (2.0f * width);
  };

  PhFaceMeasures m;
  m.eyeOpenRight = openness(36, 37, 38, 40, 41, 39);
  m.eyeOpenLeft = openness(42, 43, 44, 46, 47, 45);
  m.mouthOpen = height(p[62], p[66]);
  m.mouthWidth = (p[54] - p[48]).norm() / span;
  const PhVector2f lips = (p[62] + p[66]) * 0.5f;
  m.smileRight = height(p[48], lips);
  m.smileLeft = height(p[54], lips);
  m.browInnerRight = height(p[21], p[39]);
  m.browInnerLeft = height(p[22], p[42]);
  m.browOuterRight = height(p[17], p[36]);
  m.browOuterLeft = height(p[26], p[45]);
  return m;
}

std::map<std::string, float> phFaceExpressions(const PhFaceMeasures &m,
                                               const PhFaceMeasures &neutral) {
  std::map<std::string, float> out;
  const auto blink = [](float open, float rest) {
    // Shut at about a third of the eye's height at rest.
    return rest > 0.0f ? clamp01((rest - open) / (rest * 0.65f)) : 0.0f;
  };
  const auto wide = [](float open, float rest) {
    return rest > 0.0f ? clamp01((open - rest) / (rest * 0.35f)) : 0.0f;
  };
  out["eyeBlinkRight"] = blink(m.eyeOpenRight, neutral.eyeOpenRight);
  out["eyeBlinkLeft"] = blink(m.eyeOpenLeft, neutral.eyeOpenLeft);
  out["eyeWideRight"] = wide(m.eyeOpenRight, neutral.eyeOpenRight);
  out["eyeWideLeft"] = wide(m.eyeOpenLeft, neutral.eyeOpenLeft);
  out["jawOpen"] = clamp01((m.mouthOpen - neutral.mouthOpen) / 0.5f);
  // A smile lifts the corners and pulls them apart.
  const float wider = clamp01((m.mouthWidth - neutral.mouthWidth) /
                              (neutral.mouthWidth * 0.2f));
  out["mouthSmileRight"] =
      clamp01(0.6f * clamp01((m.smileRight - neutral.smileRight) / 0.1f) +
              0.4f * wider);
  out["mouthSmileLeft"] = clamp01(
      0.6f * clamp01((m.smileLeft - neutral.smileLeft) / 0.1f) + 0.4f * wider);
  out["mouthPucker"] = neutral.mouthWidth > 0.0f
                           ? clamp01((neutral.mouthWidth - m.mouthWidth) /
                                     (neutral.mouthWidth * 0.25f))
                           : 0.0f;
  const float innerUp = ((m.browInnerRight - neutral.browInnerRight) +
                         (m.browInnerLeft - neutral.browInnerLeft)) *
                        0.5f;
  out["browInnerUp"] = clamp01(innerUp / 0.12f);
  out["browOuterUpRight"] =
      clamp01((m.browOuterRight - neutral.browOuterRight) / 0.12f);
  out["browOuterUpLeft"] =
      clamp01((m.browOuterLeft - neutral.browOuterLeft) / 0.12f);
  out["browDownRight"] =
      clamp01((neutral.browInnerRight - m.browInnerRight) / 0.08f);
  out["browDownLeft"] =
      clamp01((neutral.browInnerLeft - m.browInnerLeft) / 0.08f);
  return out;
}

std::map<std::string, float>
phMirrorFaceExpressions(const std::map<std::string, float> &expressions) {
  std::map<std::string, float> out;
  const auto swapSide = [](const std::string &name) {
    for (const auto &[from, to] :
         {std::pair<std::string, std::string>{"Left", "Right"},
          {"Right", "Left"}})
      if (name.size() > from.size() &&
          name.compare(name.size() - from.size(), from.size(), from) == 0)
        return name.substr(0, name.size() - from.size()) + to;
    return name;
  };
  for (const auto &[name, weight] : expressions)
    out[swapSide(name)] = weight;
  return out;
}

std::optional<PhHeadPose> phSolveHeadPose(const PhFace &face,
                                          const PhCameraIntrinsics &lens) {
  std::vector<PhVector3f> model;
  std::vector<PhVector2f> seen;
  if (!lens.isValid() || !correspondences(face, model, seen))
    return std::nullopt;
  const auto eyes = phFaceEyes(face);
  if (!eyes)
    return std::nullopt;
  const float eyeSpan = ((*eyes)[1] - (*eyes)[0]).norm();
  if (eyeSpan < 2.0f)
    return std::nullopt;

  // Start square on to the camera, as far away as the eyes' span says, the
  // nose where it was seen.
  const double depth =
      static_cast<double>(lens.fx) * (kLeftEye.x() - kRightEye.x()) / eyeSpan;
  const PhVector2f nose = model.front() == kNoseTip ? seen.front() : seen[2];
  const PhVector3f start =
      lens.deproject(nose.x(), nose.y(), static_cast<float>(depth));
  Vector6d pose;
  pose << 0.0, 0.0, 0.0, start.x(), start.y(), start.z();

  // Levenberg-Marquardt, with the Jacobian by differences: six unknowns and a
  // dozen residuals.
  double lambda = 1e-3;
  Eigen::VectorXd r = residuals(pose, model, seen, lens);
  double cost = r.squaredNorm();
  for (int iteration = 0; iteration < 50; ++iteration) {
    Eigen::MatrixXd jacobian(r.size(), 6);
    for (int k = 0; k < 6; ++k) {
      Vector6d nudged = pose;
      const double step = k < 3 ? 1e-5 : 1e-6 + 1e-5 * std::abs(pose(k));
      nudged(k) += step;
      jacobian.col(k) = (residuals(nudged, model, seen, lens) - r) / step;
    }
    const Eigen::Matrix<double, 6, 6> normal = jacobian.transpose() * jacobian;
    const Vector6d gradient = jacobian.transpose() * r;
    bool improved = false;
    for (int attempt = 0; attempt < 10 && !improved; ++attempt) {
      Eigen::Matrix<double, 6, 6> damped = normal;
      damped.diagonal() += lambda * normal.diagonal().cwiseMax(1e-9);
      const Vector6d delta = damped.ldlt().solve(-gradient);
      const Vector6d tried = pose + delta;
      const Eigen::VectorXd triedResiduals =
          residuals(tried, model, seen, lens);
      const double triedCost = triedResiduals.squaredNorm();
      if (triedCost < cost) {
        const bool settled = cost - triedCost < 1e-10 * (1.0 + cost);
        pose = tried;
        r = triedResiduals;
        cost = triedCost;
        lambda = std::max(lambda * 0.3, 1e-9);
        improved = true;
        if (settled)
          iteration = 50;
      } else {
        lambda *= 10.0;
      }
    }
    if (!improved)
      break;
  }
  if (pose(5) <= 0.0)
    return std::nullopt;

  PhHeadPose out;
  out.position = fromEigen(Eigen::Vector3d(pose.tail<3>()));
  out.rotation = fromEigen(Eigen::Quaterniond(rotationOf(pose.head<3>()))
                               .cast<float>()
                               .normalized());
  out.error =
      static_cast<float>(std::sqrt(cost / static_cast<double>(model.size())));
  return out;
}

std::array<PhVector3f, 5> phAverageFace5() {
  return {kRightEye, kLeftEye, kNoseTip, kRightMouth, kLeftMouth};
}

PhCameraIntrinsics phAssumedFaceLens(int width, int height) {
  if (width <= 0 || height <= 0)
    return {};
  const double halfAcross = 30.0 * std::numbers::pi / 180.0;
  const double fovY = 2.0 * std::atan(std::tan(halfAcross) * height / width);
  return PhCameraIntrinsics::fromFovY(width, height, static_cast<float>(fovY));
}

PhVector3f phHeadPositionInScene(const PhVector3f &optical) {
  return PhVector3f(optical.x(), -optical.y(), optical.z());
}

PhQuaternionf phHeadRotationInScene(const PhQuaternionf &optical) {
  // The optical frame mirrored to the scene's (y flipped) on both sides, then
  // the node's axes into the head's: the head's forward is -z, its up -y.
  const Eigen::Matrix3f flip = Eigen::Vector3f(1.0f, -1.0f, 1.0f).asDiagonal();
  const Eigen::Matrix3f turned = flip * toEigen(optical) * flip;
  const Eigen::Matrix3f halfRound =
      Eigen::Vector3f(-1.0f, 1.0f, -1.0f).asDiagonal();
  return fromEigen(Eigen::Quaternionf(turned * halfRound).normalized());
}

std::shared_ptr<PhImage> phDrawFaces(const PhImage &picture,
                                     const std::vector<PhFace> &faces) {
  auto out = PhImageOps::convert(picture, PhPixelFormat::RGBA8);
  if (!out)
    return nullptr;
  const PhImagePainter paint{out->data(), out->width(), out->height()};
  const int thickness = std::max(2, out->width() / 400);
  for (const PhFace &face : faces) {
    const PhImagePainter::Colour box =
        face.person.empty() ? PhImagePainter::Colour{255, 210, 0}
                            : PhImagePainter::Colour{40, 220, 90};
    const float l = face.x, t = face.y;
    const float r = face.x + face.width, b = face.y + face.height;
    paint.line(l, t, r, t, thickness, box);
    paint.line(r, t, r, b, thickness, box);
    paint.line(r, b, l, b, thickness, box);
    paint.line(l, b, l, t, thickness, box);
    for (const PhVector2f &point : face.landmarks)
      paint.cross(point.x(), point.y(), thickness, {0, 220, 255});
  }
  return out;
}
