#include "PhPoseEstimation.hpp"
#include "PhImage.hpp"
#include "PhTensor.hpp"
#include <Eigen/Core>
#include <algorithm>
#include <cmath>
#include <numeric>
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
  JointCount
};

constexpr const char *kJointNames[JointCount] = {
    "hips",          "spine",         "neck",          "head",
    "leftUpperArm",  "leftLowerArm",  "leftHand",      "rightUpperArm",
    "rightLowerArm", "rightHand",     "leftUpperLeg",  "leftLowerLeg",
    "leftFoot",      "rightUpperLeg", "rightLowerLeg", "rightFoot",
    "leftToes",      "rightToes"};
constexpr int kJointParents[JointCount] = {
    -1,           Hips, Spine,         Neck,          Neck,     LeftUpperArm,
    LeftLowerArm, Neck, RightUpperArm, RightLowerArm, Hips,     LeftUpperLeg,
    LeftLowerLeg, Hips, RightUpperLeg, RightLowerLeg, LeftFoot, RightFoot};

// COCO / Halpe keypoints.
enum Keypoint {
  Nose = 0,
  LeftEar = 3,
  RightEar = 4,
  LeftShoulder = 5,
  RightShoulder = 6,
  LeftElbow = 7,
  RightElbow = 8,
  LeftWrist = 9,
  RightWrist = 10,
  LeftHip = 11,
  RightHip = 12,
  LeftKnee = 13,
  RightKnee = 14,
  LeftAnkle = 15,
  RightAnkle = 16,
  LeftBigToe = 20,
  RightBigToe = 21,
  LeftSmallToe = 22,
  RightSmallToe = 23,
};

// A keypoint, or the middle of two (seen only when both are).
PhKeypoint3d at(std::span<const PhKeypoint3d> k, int a, int b = -1) {
  if (a < 0 || static_cast<size_t>(a) >= k.size())
    return {};
  if (b < 0)
    return k[a];
  if (static_cast<size_t>(b) >= k.size())
    return {};
  PhKeypoint3d out;
  out.position = PhVector3f(
      Vec3(0.5f * (k[a].position.toEigen() + k[b].position.toEigen())));
  out.confidence = std::min(k[a].confidence, k[b].confidence);
  return out;
}

// The body's joints from its keypoints.
std::array<PhKeypoint3d, JointCount> jointsOf(std::span<const PhKeypoint3d> k) {
  std::array<PhKeypoint3d, JointCount> j{};
  j[Hips] = at(k, LeftHip, RightHip);
  j[Neck] = at(k, LeftShoulder, RightShoulder);
  j[Spine].position = PhVector3f(
      Vec3(j[Hips].position.toEigen() +
           0.3f * (j[Neck].position.toEigen() - j[Hips].position.toEigen())));
  j[Spine].confidence = std::min(j[Hips].confidence, j[Neck].confidence);
  // The head between the ears; the nose when an ear is hidden.
  j[Head] = at(k, LeftEar, RightEar);
  if (j[Head].confidence <= 0.0f)
    j[Head] = at(k, Nose);
  j[LeftUpperArm] = at(k, LeftShoulder);
  j[LeftLowerArm] = at(k, LeftElbow);
  j[LeftHand] = at(k, LeftWrist);
  j[RightUpperArm] = at(k, RightShoulder);
  j[RightLowerArm] = at(k, RightElbow);
  j[RightHand] = at(k, RightWrist);
  j[LeftUpperLeg] = at(k, LeftHip);
  j[LeftLowerLeg] = at(k, LeftKnee);
  j[LeftFoot] = at(k, LeftAnkle);
  j[RightUpperLeg] = at(k, RightHip);
  j[RightLowerLeg] = at(k, RightKnee);
  j[RightFoot] = at(k, RightAnkle);
  j[LeftToes] = at(k, LeftBigToe, LeftSmallToe);
  j[RightToes] = at(k, RightBigToe, RightSmallToe);
  return j;
}

} // namespace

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
  const float c = std::cos(camera.tilt), s = std::sin(camera.tilt);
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
    const PhVector3f optical = frame.intrinsics.deproject(k.x, k.y, z);
    // Optical (y down) to the scene's axes (y up), pitched down by the tilt,
    // raised by the height.
    const float x = optical.x(), up = -optical.y(), ahead = optical.z();
    out[i].position =
        PhVector3f(x, up * c - ahead * s + camera.height, up * s + ahead * c);
    out[i].confidence = std::clamp(k.score, 0.0f, 1.0f);
  }
  return out;
}

void phMeasureBody(std::span<const PhKeypoint3d> keypoints,
                   PhBodyLengths &lengths, float blend) {
  const auto j = jointsOf(keypoints);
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
}

std::shared_ptr<const std::vector<PhSkeletonJoint>>
phBodyRest(const PhBodyLengths &l, bool toes) {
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
  }
  auto joints = std::make_shared<std::vector<PhSkeletonJoint>>();
  const int count = toes ? JointCount : LeftToes;
  for (int i = 0; i < count; ++i)
    joints->push_back({kJointNames[i], kJointParents[i], PhVector3f(at[i]),
                       PhQuaternionf::Identity()});
  return joints;
}

PhSkeletonFrame
phBodyFromKeypoints(std::span<const PhKeypoint3d> keypoints,
                    std::shared_ptr<const std::vector<PhSkeletonJoint>> rest) {
  PhSkeletonFrame frame;
  if (!rest)
    return frame;
  const auto j = jointsOf(keypoints);
  frame.joints = std::move(rest);
  const size_t count = std::min<size_t>(frame.joints->size(), JointCount);
  frame.positions.resize(frame.joints->size(), PhVector3f::Zero());
  frame.confidence.resize(frame.joints->size(), 0.0f);
  for (size_t i = 0; i < count; ++i) {
    frame.positions[i] = j[i].position;
    frame.confidence[i] = j[i].confidence;
  }
  return frame;
}
