#include "codec/3d/Ph3dClip.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include <Eigen/Dense>

namespace {

// How far a value may be from where it is said to go: nobody can see it.
constexpr float kNear = 1e-5f;

bool isNear(const float *a, const float *b, size_t width) {
  for (size_t i = 0; i < width; ++i)
    if (std::abs(a[i] - b[i]) > kNear * std::max(1.0f, std::abs(a[i])))
      return false;
  return true;
}

// The value `share` of the way from one key to another.
void between(const float *a, const float *b, float share, size_t width,
             bool turns, float *out) {
  if (turns) {
    const Eigen::Quaternionf from(a[3], a[0], a[1], a[2]);
    const Eigen::Quaternionf to(b[3], b[0], b[1], b[2]);
    const Eigen::Quaternionf at = from.slerp(share, to);
    out[0] = at.x();
    out[1] = at.y();
    out[2] = at.z();
    out[3] = at.w();
    return;
  }
  for (size_t i = 0; i < width; ++i)
    out[i] = a[i] + (b[i] - a[i]) * share;
}

// Leaves out the keys the others go through by themselves.
void thin(std::vector<double> &times, std::vector<float> &values, size_t width,
          bool turns) {
  // As far as one key is asked to reach, to not look over a still hour again
  // and again.
  constexpr size_t kReach = 64;
  const size_t count = times.size();
  std::vector<size_t> kept{0};
  std::vector<float> at(width);
  const auto reaches = [&](size_t from, size_t to) {
    for (size_t i = from + 1; i < to; ++i) {
      between(&values[from * width], &values[to * width],
              static_cast<float>((times[i] - times[from]) /
                                 (times[to] - times[from])),
              width, turns, at.data());
      if (!isNear(at.data(), &values[i * width], width))
        return false;
    }
    return true;
  };
  while (kept.back() + 1 < count) {
    const size_t from = kept.back();
    size_t to = from + 1;
    while (to + 1 < count && to - from < kReach && reaches(from, to + 1))
      ++to;
    kept.push_back(to);
  }
  if (kept.size() == count)
    return;
  std::vector<double> fewerTimes;
  std::vector<float> fewer;
  for (const size_t key : kept) {
    fewerTimes.push_back(times[key]);
    fewer.insert(fewer.end(), &values[key * width],
                 &values[key * width] + width);
  }
  times = std::move(fewerTimes);
  values = std::move(fewer);
}

} // namespace

bool ph3dPose(const Eigen::Matrix4d &matrix, Ph3dPose &out) {
  out.position = PhVector3f(static_cast<float>(matrix(0, 3)),
                            static_cast<float>(matrix(1, 3)),
                            static_cast<float>(matrix(2, 3)));
  Eigen::Matrix3d axes = matrix.topLeftCorner<3, 3>();
  Eigen::Vector3d scale = axes.colwise().norm();
  for (int i = 0; i < 3; ++i)
    if (scale[i] > 0.0)
      axes.col(i) /= scale[i];
  if (axes.determinant() < 0.0) {
    scale.x() = -scale.x();
    axes.col(0) = -axes.col(0);
  }
  out.scale = PhVector3f(Eigen::Vector3f(scale.cast<float>()));
  if (scale.isZero(0.0))
    return true;

  Eigen::Matrix3d rotation = axes;
  bool square = true;
  if (!(axes.transpose() * axes).isIdentity(1e-6)) {
    const Eigen::JacobiSVD<Eigen::Matrix3d> svd(axes, Eigen::ComputeFullU |
                                                          Eigen::ComputeFullV);
    rotation = svd.matrixU() * svd.matrixV().transpose();
    if (rotation.determinant() < 0.0) {
      // Only of a transform that flattens, whose lost axis is free.
      Eigen::Matrix3d u = svd.matrixU();
      u.col(2) = -u.col(2);
      rotation = u * svd.matrixV().transpose();
    }
    square =
        scale.cwiseAbs().minCoeff() == 0.0 || axes.isApprox(rotation, 1e-3);
  }
  out.rotation = PhQuaternionf(Eigen::Quaternionf(
      Eigen::Quaterniond(rotation).normalized().cast<float>()));
  return square;
}

void Ph3dClip::addPoses(int node, const std::vector<double> &times,
                        const std::vector<Ph3dPose> &poses) {
  using Property = Ph3dDecodeChannel::Property;
  std::vector<float> positions, rotations, scales;
  Eigen::Quaternionf last = Eigen::Quaternionf::Identity();
  for (const Ph3dPose &pose : poses) {
    for (int i = 0; i < 3; ++i) {
      positions.push_back(pose.position[i]);
      scales.push_back(pose.scale[i]);
    }
    Eigen::Quaternionf turn(pose.rotation.w(), pose.rotation.x(),
                            pose.rotation.y(), pose.rotation.z());
    // The same turn, said the way that is nearer the one before.
    if (turn.dot(last) < 0.0f)
      turn.coeffs() = -turn.coeffs();
    last = turn;
    rotations.insert(rotations.end(), {turn.x(), turn.y(), turn.z(), turn.w()});
  }
  add(node, Property::Position, times, std::move(positions));
  add(node, Property::Rotation, times, std::move(rotations));
  add(node, Property::Scale, times, std::move(scales));
}

void Ph3dClip::add(int node, Ph3dDecodeChannel::Property property,
                   const std::vector<double> &times,
                   std::vector<float> values) {
  if (times.empty() || values.empty())
    return;
  const size_t width = values.size() / times.size();
  // One that never changes is the node's own.
  bool still = true;
  for (size_t key = 1; still && key < times.size(); ++key)
    still = isNear(&values[0], &values[key * width], width);
  if (still)
    return;
  Moving moving;
  moving.times = times;
  thin(moving.times, values, width,
       property == Ph3dDecodeChannel::Property::Rotation);
  moving.channel.node = node;
  moving.channel.property = property;
  moving.channel.values = std::move(values);
  _moving.push_back(std::move(moving));
}

double Ph3dClip::start() const {
  double start = std::numeric_limits<double>::infinity();
  for (const Moving &moving : _moving)
    start = std::min(start, moving.times.front());
  return start;
}

void Ph3dClip::finish(std::string name, double start, double perSecond,
                      Ph3dDecodeResult &out) {
  if (_moving.empty())
    return;
  Ph3dDecodeAnimation animation;
  animation.name = std::move(name);
  for (Moving &moving : _moving) {
    for (const double time : moving.times)
      moving.channel.times.push_back(
          static_cast<float>((time - start) / perSecond));
    animation.channels.push_back(std::move(moving.channel));
  }
  _moving.clear();
  out.animations.push_back(std::move(animation));
}
