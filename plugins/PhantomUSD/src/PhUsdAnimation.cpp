#include "PhUsdAnimation.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

#include <Eigen/Geometry>

using namespace pxr;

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

PhUsdAnimation::PhUsdAnimation(const UsdStageRefPtr &stage)
    : _start(stage->GetStartTimeCode()), _end(stage->GetEndTimeCode()),
      _perSecond(stage->GetTimeCodesPerSecond()) {
  // A range of nothing is what a file without one often says.
  _ranged = stage->HasAuthoredTimeCodeRange() && _end > _start;
  if (!(_perSecond > 0.0))
    _perSecond = 24.0;
}

std::vector<double> PhUsdAnimation::timesFor(std::vector<double> samples,
                                             bool between) const {
  if (samples.size() < 2)
    return {};
  std::ranges::sort(samples);
  if (_ranged) {
    const double first = samples.front();
    const double last = samples.back();
    std::erase_if(samples, [&](double t) { return t < _start || t > _end; });
    if (first < _start)
      samples.push_back(_start);
    if (last > _end)
      samples.push_back(_end);
    std::ranges::sort(samples);
  }
  if (between && !samples.empty()) {
    const size_t said = samples.size();
    for (size_t i = 0; i + 1 < said; ++i)
      for (double t = std::floor(samples[i]) + 1.0; t < samples[i + 1];
           t += 1.0)
        samples.push_back(t);
    std::ranges::sort(samples);
  }
  const auto same = std::ranges::unique(samples);
  samples.erase(same.begin(), same.end());
  return samples;
}

void PhUsdAnimation::addPoses(int node, const std::vector<double> &times,
                              const std::vector<PhUsdPose> &poses) {
  using Property = Ph3dDecodeChannel::Property;
  std::vector<float> positions, rotations, scales;
  Eigen::Quaternionf last = Eigen::Quaternionf::Identity();
  for (const PhUsdPose &pose : poses) {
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

void PhUsdAnimation::addWeights(int node, const std::vector<double> &times,
                                std::vector<float> weights) {
  add(node, Ph3dDecodeChannel::Property::Weights, times, std::move(weights));
}

void PhUsdAnimation::add(int node, Ph3dDecodeChannel::Property property,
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

void PhUsdAnimation::finish(std::string name, Ph3dDecodeResult &out) {
  if (_moving.empty())
    return;
  double start = _start;
  if (!_ranged) {
    start = _moving.front().times.front();
    for (const Moving &moving : _moving)
      start = std::min(start, moving.times.front());
  }
  Ph3dDecodeAnimation animation;
  animation.name = std::move(name);
  for (Moving &moving : _moving) {
    for (const double time : moving.times)
      moving.channel.times.push_back(
          static_cast<float>((time - start) / _perSecond));
    animation.channels.push_back(std::move(moving.channel));
  }
  _moving.clear();
  out.animations.push_back(std::move(animation));
}
