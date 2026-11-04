#include "PhPoseEstimation.hpp"
#include "PhDepthCamera.hpp"
#include "PhImage.hpp"
#include "PhTensor.hpp"
#include <Eigen/Core>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>
#include <optional>
#include <span>

namespace {

using Vec3 = Eigen::Vector3f;

// RGB of a pixel, whatever the 8-bit layout; false for one it cannot read.
struct Pixels {
  const uint8_t *data = nullptr;
  int width = 0, height = 0, step = 0;
  int r = 0, g = 1, b = 2;

  bool open(const PhImage &image) {
    switch (image.format()) {
    case PhPixelFormat::RGB8:
    case PhPixelFormat::RGBA8:
      break;
    case PhPixelFormat::BGR8:
    case PhPixelFormat::BGRA8:
      r = 2;
      b = 0;
      break;
    default:
      return false;
    }
    data = image.data();
    width = image.width();
    height = image.height();
    step = image.bytesPerPixel();
    return data && width > 0 && height > 0;
  }

  // Bilinear, at a point in pixel units (pixel centres at whole numbers);
  // outside the picture, `outside`.
  void sample(float x, float y, float outside, float rgb[3]) const {
    const float fx = std::floor(x), fy = std::floor(y);
    const int x0 = static_cast<int>(fx), y0 = static_cast<int>(fy);
    const float ax = x - fx, ay = y - fy;
    float sum[3] = {0, 0, 0};
    for (int dy = 0; dy < 2; ++dy)
      for (int dx = 0; dx < 2; ++dx) {
        const float w = (dx ? ax : 1 - ax) * (dy ? ay : 1 - ay);
        const int px = x0 + dx, py = y0 + dy;
        if (px < 0 || py < 0 || px >= width || py >= height) {
          for (float &s : sum)
            s += w * outside;
          continue;
        }
        const uint8_t *p = data + (static_cast<size_t>(py) * width + px) * step;
        sum[0] += w * p[r];
        sum[1] += w * p[g];
        sum[2] += w * p[b];
      }
    std::copy(sum, sum + 3, rgb);
  }
};

const float *floats(const PhTensorMap &outputs, const char *name,
                    std::vector<int64_t> &shape) {
  const auto it = outputs.find(name);
  if (it == outputs.end() || !it->second || !it->second->floatData())
    return nullptr;
  shape = it->second->shape();
  return it->second->floatData();
}

// Body joints, in the order phBodyRest lays them out.
enum Joint {
  Hips,
  Spine,
  Neck,
  Head,
  LeftUpperArm,
  LeftLowerArm,
  LeftHand,
  RightUpperArm,
  RightLowerArm,
  RightHand,
  LeftUpperLeg,
  LeftLowerLeg,
  LeftFoot,
  RightUpperLeg,
  RightLowerLeg,
  RightFoot,
  LeftToes,
  RightToes,
  LeftEye,
  RightEye,
  LeftIndexProximal,
  LeftLittleProximal,
  RightIndexProximal,
  RightLittleProximal,
  JointCount
};

constexpr const char *kJointNames[JointCount] = {"hips",
                                                 "spine",
                                                 "neck",
                                                 "head",
                                                 "leftUpperArm",
                                                 "leftLowerArm",
                                                 "leftHand",
                                                 "rightUpperArm",
                                                 "rightLowerArm",
                                                 "rightHand",
                                                 "leftUpperLeg",
                                                 "leftLowerLeg",
                                                 "leftFoot",
                                                 "rightUpperLeg",
                                                 "rightLowerLeg",
                                                 "rightFoot",
                                                 "leftToes",
                                                 "rightToes",
                                                 "leftEye",
                                                 "rightEye",
                                                 "leftIndexProximal",
                                                 "leftLittleProximal",
                                                 "rightIndexProximal",
                                                 "rightLittleProximal"};
constexpr int kJointParents[JointCount] = {
    -1,           Hips, Spine,         Neck,          Neck,      LeftUpperArm,
    LeftLowerArm, Neck, RightUpperArm, RightLowerArm, Hips,      LeftUpperLeg,
    LeftLowerLeg, Hips, RightUpperLeg, RightLowerLeg, LeftFoot,  RightFoot,
    Head,         Head, LeftHand,      LeftHand,      RightHand, RightHand};

// Which joints a body of these parts has.
bool hasJoint(const PhBodyParts &parts, int joint) {
  switch (joint) {
  case LeftToes:
  case RightToes:
    return parts.toes;
  case LeftEye:
  case RightEye:
    return parts.eyes;
  case LeftIndexProximal:
  case LeftLittleProximal:
  case RightIndexProximal:
  case RightLittleProximal:
    return parts.knuckles;
  default:
    return true;
  }
}

// Each eye joint is this much of the way from the middle of the eyes to an
// ear: about as far apart as eyes are, across as the ears are.
constexpr float kEyesAcrossEars = 0.25f;

// A keypoint, or the middle of two; with one of the two not seen, the other.
PhKeypoint3d at(std::span<const PhKeypoint3d> k, int a, int b = -1) {
  if (a < 0 || static_cast<size_t>(a) >= k.size())
    return {};
  if (b < 0 || static_cast<size_t>(b) >= k.size())
    return k[a];
  if (k[b].confidence <= 0.0f)
    return k[a];
  if (k[a].confidence <= 0.0f)
    return k[b];
  PhKeypoint3d out;
  out.position = PhVector3f(
      Vec3(0.5f * (k[a].position.toEigen() + k[b].position.toEigen())));
  out.confidence = std::min(k[a].confidence, k[b].confidence);
  return out;
}

std::array<PhKeypoint3d, JointCount> jointsOf(std::span<const PhKeypoint3d> k,
                                              const PhKeypointLayout &l) {
  std::array<PhKeypoint3d, JointCount> j{};
  // The hips only between both: one hip is a hand's width to the side, and
  // the one seen alone is often a guess at the edge of the picture.
  if (l.leftHip >= 0 && l.rightHip >= 0 &&
      k.size() > static_cast<size_t>(std::max(l.leftHip, l.rightHip)) &&
      k[l.leftHip].confidence > 0.0f && k[l.rightHip].confidence > 0.0f)
    j[Hips] = at(k, l.leftHip, l.rightHip);
  j[Neck] = at(k, l.leftShoulder, l.rightShoulder);
  j[Spine].position = PhVector3f(
      Vec3(j[Hips].position.toEigen() +
           0.3f * (j[Neck].position.toEigen() - j[Hips].position.toEigen())));
  j[Spine].confidence = std::min(j[Hips].confidence, j[Neck].confidence);
  // The head between the ears; the nose when an ear is hidden.
  j[Head] = at(k, l.leftEar, l.rightEar);
  if (j[Head].confidence <= 0.0f)
    j[Head] = at(k, l.nose);
  j[LeftUpperArm] = at(k, l.leftShoulder);
  j[LeftLowerArm] = at(k, l.leftElbow);
  j[LeftHand] = at(k, l.leftWrist);
  j[RightUpperArm] = at(k, l.rightShoulder);
  j[RightLowerArm] = at(k, l.rightElbow);
  j[RightHand] = at(k, l.rightWrist);
  j[LeftUpperLeg] = at(k, l.leftHip);
  j[LeftLowerLeg] = at(k, l.leftKnee);
  j[LeftFoot] = at(k, l.leftAnkle);
  j[RightUpperLeg] = at(k, l.rightHip);
  j[RightLowerLeg] = at(k, l.rightKnee);
  j[RightFoot] = at(k, l.rightAnkle);
  j[LeftToes] = at(k, l.leftToe, l.leftToe2);
  j[RightToes] = at(k, l.rightToe, l.rightToe2);
  // The eyes: where the two look from, and across as the ears are -- a
  // model's eyes are close together and its face flattened, the ears far
  // apart. Only with both ears, the head between them as the rest has it.
  const auto seen = [&](int i) {
    return i >= 0 && static_cast<size_t>(i) < k.size() &&
           k[i].confidence > 0.0f;
  };
  if (seen(l.leftEar) && seen(l.rightEar) && seen(l.leftEye) &&
      seen(l.rightEye)) {
    const PhKeypoint3d eyes = at(k, l.leftEye, l.rightEye);
    const Vec3 half = kEyesAcrossEars * (k[l.leftEar].position.toEigen() -
                                         k[l.rightEar].position.toEigen());
    j[LeftEye].position = PhVector3f(Vec3(eyes.position.toEigen() + half));
    j[RightEye].position = PhVector3f(Vec3(eyes.position.toEigen() - half));
    j[LeftEye].confidence = j[RightEye].confidence =
        std::min(eyes.confidence,
                 std::min(k[l.leftEar].confidence, k[l.rightEar].confidence));
  }
  j[LeftIndexProximal] = at(k, l.leftIndex);
  j[LeftLittleProximal] = at(k, l.leftPinky);
  j[RightIndexProximal] = at(k, l.rightIndex);
  j[RightLittleProximal] = at(k, l.rightPinky);
  return j;
}

// Optical (y down) to a Skeleton's axes (y up), pitched down by the camera's
// tilt and raised by its height.
PhVector3f placed(const PhVector3f &optical, const PhCameraPlacement &camera) {
  const float c = std::cos(camera.tilt), s = std::sin(camera.tilt);
  const float x = optical.x(), up = -optical.y(), ahead = optical.z();
  return PhVector3f(x, up * c - ahead * s + camera.height, up * s + ahead * c);
}

} // namespace

bool phPictureInputIsNhwc(const std::vector<int64_t> &shape) {
  return shape.size() == 4 && shape[3] == 3 && shape[1] != 3;
}

std::pair<int, int> phPictureInputSize(const std::vector<int64_t> &shape) {
  if (shape.size() != 4)
    return {0, 0};
  if (phPictureInputIsNhwc(shape))
    return {static_cast<int>(shape[2]), static_cast<int>(shape[1])};
  if (shape[1] == 3)
    return {static_cast<int>(shape[3]), static_cast<int>(shape[2])};
  return {0, 0};
}

std::shared_ptr<PhTensor> phDetectorInput(const PhImage &rgb, int size,
                                          float &scale) {
  Pixels in;
  if (!in.open(rgb) || size <= 0)
    return nullptr;
  scale = std::min(static_cast<float>(size) / in.height,
                   static_cast<float>(size) / in.width);
  const int w = std::max(1, static_cast<int>(in.width * scale));
  const int h = std::max(1, static_cast<int>(in.height * scale));
  // Each axis is scaled by its own whole-pixel size, as a resize to (w, h)
  // does.
  const float sx = static_cast<float>(in.width) / w;
  const float sy = static_cast<float>(in.height) / h;
  auto tensor = PhTensor::zeros({1, 3, size, size});
  float *out = tensor->floatData();
  const size_t plane = static_cast<size_t>(size) * size;
  std::fill(out, out + 3 * plane, 114.0f);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      float rgbValue[3];
      // Clamped at the edge, as a resize samples it.
      in.sample(std::clamp((x + 0.5f) * sx - 0.5f, 0.0f, in.width - 1.0f),
                std::clamp((y + 0.5f) * sy - 0.5f, 0.0f, in.height - 1.0f),
                0.0f, rgbValue);
      const size_t i = static_cast<size_t>(y) * size + x;
      // BGR, as the detector was trained.
      out[i] = rgbValue[2];
      out[plane + i] = rgbValue[1];
      out[2 * plane + i] = rgbValue[0];
    }
  tensor->setLayout(PhTensorLayout::NCHW);
  return tensor;
}

std::vector<PhPersonBox> phDetectorPeople(const PhTensorMap &outputs,
                                          float scale, float threshold) {
  std::vector<PhPersonBox> people;
  std::vector<int64_t> shape;
  const float *dets = floats(outputs, "dets", shape);
  if (!dets || shape.size() != 3 || shape[2] < 5 || scale <= 0.0f)
    return people;
  const int64_t count = shape[1];
  // Labels: 0 is a person. A detector of people only may give none.
  const int64_t *labels = nullptr;
  if (const auto it = outputs.find("labels");
      it != outputs.end() && it->second &&
      it->second->dtype() == PhTensorDType::Int64 &&
      it->second->elementCount() >= count)
    labels = reinterpret_cast<const int64_t *>(it->second->data());
  for (int64_t i = 0; i < count; ++i) {
    const float *d = dets + i * shape[2];
    if (d[4] < threshold || (labels && labels[i] != 0))
      continue;
    people.push_back(
        {d[0] / scale, d[1] / scale, d[2] / scale, d[3] / scale, d[4]});
  }
  std::sort(people.begin(), people.end(),
            [](const PhPersonBox &a, const PhPersonBox &b) {
              return a.score > b.score;
            });
  return people;
}

PhPoseCrop phPoseCropOf(const PhPersonBox &box, int inputWidth, int inputHeight,
                        float padding) {
  PhPoseCrop crop;
  crop.centerX = 0.5f * (box.x1 + box.x2);
  crop.centerY = 0.5f * (box.y1 + box.y2);
  crop.width = (box.x2 - box.x1) * padding;
  crop.height = (box.y2 - box.y1) * padding;
  // Widened or heightened to the model's aspect, never cut.
  const float aspect = static_cast<float>(inputWidth) / inputHeight;
  if (crop.width > crop.height * aspect)
    crop.height = crop.width / aspect;
  else
    crop.width = crop.height * aspect;
  return crop;
}

std::shared_ptr<PhTensor> phPoseInput(const PhImage &rgb,
                                      const PhPoseCrop &crop, int inputWidth,
                                      int inputHeight) {
  Pixels in;
  if (!in.open(rgb) || crop.width <= 0.0f || inputWidth <= 0 ||
      inputHeight <= 0)
    return nullptr;
  static constexpr float kMean[3] = {123.675f, 116.28f, 103.53f};
  static constexpr float kStd[3] = {58.395f, 57.12f, 57.375f};
  auto tensor = PhTensor::zeros({1, 3, inputHeight, inputWidth});
  float *out = tensor->floatData();
  const size_t plane = static_cast<size_t>(inputWidth) * inputHeight;
  const float perPixel = crop.width / inputWidth;
  for (int v = 0; v < inputHeight; ++v)
    for (int u = 0; u < inputWidth; ++u) {
      float rgbValue[3];
      // The model's pixel (u, v) is the crop's centre plus its offset.
      in.sample((u - 0.5f * inputWidth) * perPixel + crop.centerX,
                (v - 0.5f * inputHeight) * perPixel + crop.centerY, 0.0f,
                rgbValue);
      const size_t i = static_cast<size_t>(v) * inputWidth + u;
      for (int c = 0; c < 3; ++c)
        out[c * plane + i] = (rgbValue[c] - kMean[c]) / kStd[c];
    }
  tensor->setLayout(PhTensorLayout::NCHW);
  return tensor;
}

std::vector<PhKeypoint2d> phPoseKeypoints(const PhTensorMap &outputs,
                                          const PhPoseCrop &crop,
                                          int inputWidth, int inputHeight,
                                          float splitRatio) {
  std::vector<PhKeypoint2d> keypoints;
  std::vector<int64_t> xs, ys;
  const float *x = floats(outputs, "simcc_x", xs);
  const float *y = floats(outputs, "simcc_y", ys);
  if (!x || !y || xs.size() != 3 || ys.size() != 3 || xs[1] != ys[1] ||
      splitRatio <= 0.0f)
    return keypoints;
  const int64_t count = xs[1], wx = xs[2], wy = ys[2];
  for (int64_t k = 0; k < count; ++k) {
    const float *rowX = x + k * wx;
    const float *rowY = y + k * wy;
    const int64_t ix = std::max_element(rowX, rowX + wx) - rowX;
    const int64_t iy = std::max_element(rowY, rowY + wy) - rowY;
    PhKeypoint2d point;
    // The model's pixel back to the picture's.
    point.x = (static_cast<float>(ix) / splitRatio) / inputWidth * crop.width +
              crop.centerX - 0.5f * crop.width;
    point.y =
        (static_cast<float>(iy) / splitRatio) / inputHeight * crop.height +
        crop.centerY - 0.5f * crop.height;
    // As sure as the less sure of the two axes.
    point.score = std::min(rowX[ix], rowY[iy]);
    keypoints.push_back(point);
  }
  return keypoints;
}

std::optional<PhPersonBox>
phPersonBoxFromKeypoints(std::span<const PhKeypoint2d> keypoints,
                         float threshold, size_t minimum, float expansion) {
  PhPersonBox box{1e30f, 1e30f, -1e30f, -1e30f, 0.0f};
  size_t sure = 0;
  float score = 0.0f;
  for (const auto &k : keypoints) {
    if (k.score < threshold)
      continue;
    box.x1 = std::min(box.x1, k.x);
    box.y1 = std::min(box.y1, k.y);
    box.x2 = std::max(box.x2, k.x);
    box.y2 = std::max(box.y2, k.y);
    score += k.score;
    ++sure;
  }
  if (sure < std::max<size_t>(minimum, 2) || box.x2 <= box.x1 ||
      box.y2 <= box.y1)
    return std::nullopt;
  const float cx = 0.5f * (box.x1 + box.x2), cy = 0.5f * (box.y1 + box.y2);
  const float hw = 0.5f * expansion * (box.x2 - box.x1);
  const float hh = 0.5f * expansion * (box.y2 - box.y1);
  return PhPersonBox{cx - hw, cy - hh, cx + hw, cy + hh,
                     score / static_cast<float>(sure)};
}

std::vector<PhKeypoint3d>
phLiftKeypoints(std::span<const PhKeypoint2d> keypoints,
                const PhDepthFrame &frame, const PhCameraPlacement &camera,
                float threshold) {
  std::vector<PhKeypoint3d> out(keypoints.size());
  const PhImage *depth = frame.depth.get();
  if (!depth || depth->format() != PhPixelFormat::R32F ||
      !frame.intrinsics.isValid())
    return out;
  const float *metres = reinterpret_cast<const float *>(depth->data());
  const int width = depth->width(), height = depth->height();
  constexpr int kRadius = 4;
  std::vector<float> around;
  for (size_t i = 0; i < keypoints.size(); ++i) {
    const PhKeypoint2d &k = keypoints[i];
    if (k.score < threshold)
      continue;
    const int cx = static_cast<int>(std::lround(k.x));
    const int cy = static_cast<int>(std::lround(k.y));
    around.clear();
    for (int y = std::max(0, cy - kRadius);
         y <= std::min(height - 1, cy + kRadius); ++y)
      for (int x = std::max(0, cx - kRadius);
           x <= std::min(width - 1, cx + kRadius); ++x) {
        const float z = metres[static_cast<size_t>(y) * width + x];
        if (z > 0.0f && std::isfinite(z) &&
            (frame.maxRange <= 0.0f || z <= frame.maxRange))
          around.push_back(z);
      }
    if (around.size() < 3)
      continue;
    // The near fifth: the body, not what is behind its edge.
    const size_t pick = around.size() / 5;
    std::nth_element(around.begin(), around.begin() + pick, around.end());
    const float z = around[pick];
    out[i].position = placed(frame.intrinsics.deproject(k.x, k.y, z), camera);
    out[i].confidence = std::clamp(k.score, 0.0f, 1.0f);
  }
  return out;
}

void phMeasureBody(std::span<const PhKeypoint3d> keypoints,
                   PhBodyLengths &lengths, float blend,
                   const PhKeypointLayout &layout) {
  const auto j = jointsOf(keypoints, layout);
  const auto distance = [&](const PhKeypoint3d &a, const PhKeypoint3d &b) {
    return a.confidence > 0.0f && b.confidence > 0.0f
               ? (a.position.toEigen() - b.position.toEigen()).norm()
               : -1.0f;
  };
  const auto take = [&](float &length, std::initializer_list<float> seen) {
    float sum = 0.0f;
    int count = 0;
    for (float d : seen)
      if (d > 0.0f) {
        sum += d;
        ++count;
      }
    if (count)
      length += blend * (sum / count - length);
  };
  take(lengths.hipWidth, {distance(j[LeftUpperLeg], j[RightUpperLeg])});
  take(lengths.shoulderWidth, {distance(j[LeftUpperArm], j[RightUpperArm])});
  take(lengths.torso, {distance(j[Hips], j[Neck])});
  take(lengths.neck, {distance(j[Neck], j[Head])});
  take(lengths.upperArm, {distance(j[LeftUpperArm], j[LeftLowerArm]),
                          distance(j[RightUpperArm], j[RightLowerArm])});
  take(lengths.lowerArm, {distance(j[LeftLowerArm], j[LeftHand]),
                          distance(j[RightLowerArm], j[RightHand])});
  take(lengths.upperLeg, {distance(j[LeftUpperLeg], j[LeftLowerLeg]),
                          distance(j[RightUpperLeg], j[RightLowerLeg])});
  take(lengths.lowerLeg, {distance(j[LeftLowerLeg], j[LeftFoot]),
                          distance(j[RightLowerLeg], j[RightFoot])});
  take(lengths.foot, {distance(j[LeftFoot], j[LeftToes]),
                      distance(j[RightFoot], j[RightToes])});

  // Where the eyes are from the head, in the trunk's frame: taken as where
  // they are on average, a person looking the way their body faces.
  const PhKeypoint3d leftEar = at(keypoints, layout.leftEar);
  const PhKeypoint3d rightEar = at(keypoints, layout.rightEar);
  const PhKeypoint3d eyes = at(keypoints, layout.leftEye, layout.rightEye);
  const auto both = [&](int a, int b) {
    return a >= 0 && b >= 0 &&
           static_cast<size_t>(std::max(a, b)) < keypoints.size() &&
           keypoints[a].confidence > 0.0f && keypoints[b].confidence > 0.0f;
  };
  take(lengths.earWidth, {distance(leftEar, rightEar)});
  if (both(layout.leftEar, layout.rightEar) &&
      both(layout.leftEye, layout.rightEye) &&
      both(layout.leftShoulder, layout.rightShoulder) &&
      both(layout.leftHip, layout.rightHip)) {
    const Vec3 left = (j[LeftUpperArm].position.toEigen() -
                       j[RightUpperArm].position.toEigen())
                          .normalized();
    Vec3 up = j[Neck].position.toEigen() - j[Hips].position.toEigen();
    up -= up.dot(left) * left;
    if (up.squaredNorm() > 1e-8f) {
      up.normalize();
      const Vec3 forward = up.cross(left);
      const Vec3 d = eyes.position.toEigen() - j[Head].position.toEigen();
      lengths.eyesUp += blend * (d.dot(up) - lengths.eyesUp);
      lengths.eyesForward += blend * (d.dot(forward) - lengths.eyesForward);
    }
  }
}

PhBodyParts phBodyPartsOf(const PhKeypointLayout &layout, size_t count) {
  const auto has = [&](int a, int b) {
    return a >= 0 && b >= 0 && static_cast<size_t>(std::max(a, b)) < count;
  };
  PhBodyParts parts;
  parts.toes = has(layout.leftToe, layout.rightToe);
  parts.eyes = has(layout.leftEye, layout.rightEye) &&
               has(layout.leftEar, layout.rightEar);
  parts.knuckles = has(layout.leftIndex, layout.rightIndex) &&
                   has(layout.leftPinky, layout.rightPinky);
  return parts;
}

std::shared_ptr<const std::vector<PhSkeletonJoint>>
phBodyRest(const PhBodyLengths &l, const PhBodyParts &parts) {
  // A T-pose facing -z, its left at +x, standing on y = 0.
  const float hips = l.upperLeg + l.lowerLeg + l.ankle;
  const float shoulders = hips + l.torso;
  const float hx = 0.5f * l.hipWidth, sx = 0.5f * l.shoulderWidth;
  Vec3 at[JointCount];
  at[Hips] = {0, hips, 0};
  at[Spine] = {0, hips + 0.3f * l.torso, 0};
  at[Neck] = {0, shoulders, 0};
  at[Head] = {0, shoulders + l.neck, 0};
  for (int side = 0; side < 2; ++side) {
    const float x = side == 0 ? 1.0f : -1.0f;
    const int arm = side == 0 ? LeftUpperArm : RightUpperArm;
    const int leg = side == 0 ? LeftUpperLeg : RightUpperLeg;
    at[arm] = {x * sx, shoulders, 0};
    at[arm + 1] = {x * (sx + l.upperArm), shoulders, 0};
    at[arm + 2] = {x * (sx + l.upperArm + l.lowerArm), shoulders, 0};
    at[leg] = {x * hx, hips, 0};
    at[leg + 1] = {x * hx, hips - l.upperLeg, 0};
    at[leg + 2] = {x * hx, l.ankle, 0};
    at[side == 0 ? LeftToes : RightToes] = {x * hx, 0.02f, -l.foot};
    // A head's eyes and a hand's knuckles as a person's are, about: the eyes
    // in front of the ears and a little above, the hand palm down with its
    // thumb forward (the index finger's knuckle in front of the little one's).
    at[side == 0 ? LeftEye : RightEye] =
        at[Head] +
        Vec3(x * kEyesAcrossEars * l.earWidth, l.eyesUp, -l.eyesForward);
    const Vec3 hand = at[arm + 2];
    at[side == 0 ? LeftIndexProximal : RightIndexProximal] =
        hand + Vec3(x * 0.09f, 0, -0.03f);
    at[side == 0 ? LeftLittleProximal : RightLittleProximal] =
        hand + Vec3(x * 0.08f, 0, 0.035f);
  }
  auto joints = std::make_shared<std::vector<PhSkeletonJoint>>();
  std::array<int, JointCount> slot{};
  for (int i = 0; i < JointCount; ++i) {
    slot[i] = -1;
    if (!hasJoint(parts, i))
      continue;
    slot[i] = static_cast<int>(joints->size());
    joints->push_back({kJointNames[i],
                       kJointParents[i] < 0 ? -1 : slot[kJointParents[i]],
                       PhVector3f(at[i]), PhQuaternionf::Identity()});
  }
  return joints;
}

PhSkeletonFrame
phBodyFromKeypoints(std::span<const PhKeypoint3d> keypoints,
                    std::shared_ptr<const std::vector<PhSkeletonJoint>> rest,
                    const PhKeypointLayout &layout) {
  PhSkeletonFrame frame;
  if (!rest)
    return frame;
  const auto j = jointsOf(keypoints, layout);
  frame.joints = std::move(rest);
  const auto &joints = *frame.joints;
  frame.positions.resize(joints.size(), PhVector3f::Zero());
  frame.confidence.resize(joints.size(), 0.0f);
  // By name: the rest holds the joints its parts have, in this order.
  for (size_t s = 0, i = 0; s < joints.size(); ++s) {
    while (i < JointCount && joints[s].name != kJointNames[i])
      ++i;
    if (i == JointCount)
      break;
    frame.positions[s] = j[i].position;
    frame.confidence[s] = j[i].confidence;
  }
  return frame;
}

const PhKeypointLayout &phCocoLayout() {
  static const PhKeypointLayout layout = [] {
    PhKeypointLayout l;
    l.nose = 0;
    l.leftEye = 1;
    l.rightEye = 2;
    l.leftEar = 3;
    l.rightEar = 4;
    l.leftShoulder = 5;
    l.rightShoulder = 6;
    l.leftElbow = 7;
    l.rightElbow = 8;
    l.leftWrist = 9;
    l.rightWrist = 10;
    l.leftHip = 11;
    l.rightHip = 12;
    l.leftKnee = 13;
    l.rightKnee = 14;
    l.leftAnkle = 15;
    l.rightAnkle = 16;
    l.mirror = {{1, 2},  {3, 4},   {5, 6},   {7, 8},
                {9, 10}, {11, 12}, {13, 14}, {15, 16}};
    return l;
  }();
  return layout;
}

const PhKeypointLayout &phHalpeLayout() {
  static const PhKeypointLayout layout = [] {
    PhKeypointLayout l = phCocoLayout();
    l.leftToe = 20;
    l.rightToe = 21;
    l.leftToe2 = 22;
    l.rightToe2 = 23;
    l.mirror.insert(l.mirror.end(), {{20, 21}, {22, 23}, {24, 25}});
    return l;
  }();
  return layout;
}

const PhKeypointLayout &phBlazePoseLayout() {
  static const PhKeypointLayout layout = [] {
    PhKeypointLayout l;
    l.nose = 0;
    l.leftEar = 7;
    l.rightEar = 8;
    l.leftShoulder = 11;
    l.rightShoulder = 12;
    l.leftElbow = 13;
    l.rightElbow = 14;
    l.leftWrist = 15;
    l.rightWrist = 16;
    l.leftHip = 23;
    l.rightHip = 24;
    l.leftKnee = 25;
    l.rightKnee = 26;
    l.leftAnkle = 27;
    l.rightAnkle = 28;
    l.leftToe = 31; // the foot's index point
    l.rightToe = 32;
    l.leftEye = 2;
    l.rightEye = 5;
    l.leftPinky = 17;
    l.rightPinky = 18;
    l.leftIndex = 19;
    l.rightIndex = 20;
    l.mirror = {{1, 4},   {2, 5},   {3, 6},   {7, 8},   {9, 10},  {11, 12},
                {13, 14}, {15, 16}, {17, 18}, {19, 20}, {21, 22}, {23, 24},
                {25, 26}, {27, 28}, {29, 30}, {31, 32}};
    return l;
  }();
  return layout;
}

PhPoseRoi phLandmarkRoiOfBox(const PhPersonBox &box, float enlarge) {
  PhPoseRoi roi;
  roi.centerX = 0.5f * (box.x1 + box.x2);
  roi.centerY = 0.5f * (box.y1 + box.y2);
  roi.size = std::max(box.x2 - box.x1, box.y2 - box.y1) * enlarge;
  return roi;
}

std::shared_ptr<PhTensor> phLandmarkInput(const PhImage &rgb,
                                          const PhPoseRoi &roi, int size) {
  Pixels in;
  if (!in.open(rgb) || roi.size <= 0.0f || size <= 0)
    return nullptr;
  auto tensor = PhTensor::zeros({1, size, size, 3});
  float *out = tensor->floatData();
  const float perPixel = roi.size / size;
  const float c = std::cos(roi.rotation), s = std::sin(roi.rotation);
  for (int v = 0; v < size; ++v)
    for (int u = 0; u < size; ++u) {
      // The square's pixel, turned with it, from its centre.
      const float ox = (u - 0.5f * size) * perPixel;
      const float oy = (v - 0.5f * size) * perPixel;
      float rgbValue[3];
      in.sample(roi.centerX + c * ox - s * oy, roi.centerY + s * ox + c * oy,
                0.0f, rgbValue);
      float *pixel = out + (static_cast<size_t>(v) * size + u) * 3;
      for (int ch = 0; ch < 3; ++ch)
        pixel[ch] = rgbValue[ch] / 255.0f;
    }
  tensor->setLayout(PhTensorLayout::NHWC);
  return tensor;
}

PhLandmarks phReadLandmarks(const PhTensorMap &outputs, const PhPoseRoi &roi,
                            int size) {
  PhLandmarks out;
  // Told apart by their widths: 39 x 5 landmarks, 1 presence, 39 x 3 metres.
  const float *landmarks = nullptr, *world = nullptr, *presence = nullptr;
  for (const auto &[name, tensor] : outputs) {
    if (!tensor || !tensor->floatData() || tensor->rank() != 2)
      continue;
    switch (tensor->dim(1)) {
    case 195:
      landmarks = tensor->floatData();
      break;
    case 117:
      world = tensor->floatData();
      break;
    case 1:
      presence = tensor->floatData();
      break;
    default:
      break;
    }
  }
  if (!landmarks || !world || !presence || size <= 0)
    return out;
  out.presence = presence[0];
  const float perPixel = roi.size / size;
  const float c = std::cos(roi.rotation), s = std::sin(roi.rotation);
  const auto sigmoid = [](float x) { return 1.0f / (1.0f + std::exp(-x)); };
  out.image.resize(39);
  out.world.resize(39);
  for (int k = 0; k < 39; ++k) {
    const float *l = landmarks + k * 5;
    const float ox = (l[0] - 0.5f * size) * perPixel;
    const float oy = (l[1] - 0.5f * size) * perPixel;
    out.image[k] = {roi.centerX + c * ox - s * oy,
                    roi.centerY + s * ox + c * oy, sigmoid(l[3])};
    // Metres in the square's axes (y down, z away): turned back with it, and
    // y up for a Skeleton.
    const float *w = world + k * 3;
    out.world[k] =
        PhVector3f(c * w[0] - s * w[1], -(s * w[0] + c * w[1]), w[2]);
  }
  return out;
}

std::optional<PhPoseRoi> phLandmarkRoiOfLandmarks(const PhLandmarks &landmarks,
                                                  float enlarge) {
  if (landmarks.image.size() < 35)
    return std::nullopt;
  const PhKeypoint2d &hips = landmarks.image[33];
  const PhKeypoint2d &scale = landmarks.image[34];
  const float dx = scale.x - hips.x, dy = scale.y - hips.y;
  const float reach = std::hypot(dx, dy);
  if (reach < 1.0f)
    return std::nullopt;
  PhPoseRoi roi;
  roi.centerX = hips.x;
  roi.centerY = hips.y;
  roi.size = 2.0f * reach * enlarge;
  // Turned so the body's scale point is straight up from the hips.
  float rotation = std::numbers::pi_v<float> / 2.0f - std::atan2(-dy, dx);
  const float turn = 2.0f * std::numbers::pi_v<float>;
  rotation -= turn * std::floor((rotation + std::numbers::pi_v<float>) / turn);
  roi.rotation = rotation;
  return roi;
}

std::vector<PhKeypoint3d> phPlaceLandmarks(const PhLandmarks &landmarks,
                                           PhSensorIntrinsics k,
                                           int pictureWidth, int pictureHeight,
                                           const PhCameraPlacement &camera,
                                           float threshold) {
  const size_t count = std::min<size_t>(33, landmarks.world.size());
  std::vector<PhKeypoint3d> out(count);
  if (count < 29 || landmarks.image.size() < count)
    return out;
  if (!k.isValid() || k.width != pictureWidth)
    k = PhSensorIntrinsics::fromFovY(pictureWidth, pictureHeight,
                                     50.0f * std::numbers::pi_v<float> /
                                         180.0f);
  // How far away: each limb seen, its length across the picture against the
  // same in metres (only the part of it across the view: the picture does not
  // show depth).
  static constexpr int kLimbs[][2] = {{11, 23}, {12, 24}, {23, 25}, {24, 26},
                                      {25, 27}, {26, 28}, {11, 13}, {12, 14},
                                      {13, 15}, {14, 16}, {11, 12}, {23, 24}};
  std::vector<float> distances;
  for (const auto &limb : kLimbs) {
    const auto &a = landmarks.image[limb[0]];
    const auto &b = landmarks.image[limb[1]];
    if (a.score < threshold || b.score < threshold)
      continue;
    const float pixels = std::hypot(a.x - b.x, a.y - b.y);
    const Vec3 metres =
        landmarks.world[limb[0]].toEigen() - landmarks.world[limb[1]].toEigen();
    const float across = std::hypot(metres.x(), metres.y());
    if (pixels > 4.0f && across > 0.05f)
      distances.push_back(0.5f * (k.fx + k.fy) * across / pixels);
  }
  if (distances.empty())
    return out;
  std::nth_element(distances.begin(), distances.begin() + distances.size() / 2,
                   distances.end());
  const float distance = distances[distances.size() / 2];
  // The hips' middle at that distance, along the ray through it.
  const auto &l = landmarks.image[23];
  const auto &r = landmarks.image[24];
  const PhVector3f hips =
      k.deproject(0.5f * (l.x + r.x), 0.5f * (l.y + r.y), distance);
  for (size_t i = 0; i < count; ++i) {
    if (landmarks.image[i].score < threshold)
      continue;
    // The shape about the hips, in the camera's optical axes (y down).
    const PhVector3f &w = landmarks.world[i];
    const PhVector3f optical(hips.x() + w.x(), hips.y() - w.y(),
                             hips.z() + w.z());
    out[i].position = placed(optical, camera);
    out[i].confidence = landmarks.image[i].score;
  }
  return out;
}

void phDropKeypointsAtEdge(std::span<PhKeypoint2d> keypoints, int width,
                           int height) {
  const float margin =
      std::max(2.0f, kPhKeypointEdgeMargin *
                         static_cast<float>(std::min(width, height)));
  for (PhKeypoint2d &k : keypoints)
    if (k.x < margin || k.y < margin ||
        k.x > static_cast<float>(width - 1) - margin ||
        k.y > static_cast<float>(height - 1) - margin)
      k.score = 0.0f;
}
