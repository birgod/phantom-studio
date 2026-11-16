#include "PhKimodoPerformance.hpp"

#include <algorithm>
#include <cmath>

namespace {

int rootOf(const std::vector<PhBvhJoint> &joints) {
  for (size_t j = 0; j < joints.size(); ++j)
    if (joints[j].parent < 0)
      return static_cast<int>(j);
  return -1;
}

} // namespace

void PhKimodoPerformance::append(const PhBvhTake &take, bool continues) {
  if (take.frameCount() == 0)
    return;
  if (_joints.empty()) {
    _joints = take.joints;
    _frameTime = take.frameTime > 0.0 ? take.frameTime : 1.0 / 30.0;
  }
  if (take.joints.size() != _joints.size())
    return;
  const int root = rootOf(take.joints);
  for (size_t f = continues && !_frames.empty() ? 1 : 0; f < take.frameCount();
       ++f)
    _frames.push_back({take.rotations[f],
                       root >= 0 ? take.positions[f][static_cast<size_t>(root)]
                                 : PhVector3f::Zero()});
}

void PhKimodoPerformance::clear() {
  _frames.clear();
  _playhead = 0.0;
}

double PhKimodoPerformance::ahead() const {
  if (_frames.empty())
    return 0.0;
  return std::max(0.0, static_cast<double>(_frames.size() - 1) - _playhead) *
         _frameTime;
}

bool PhKimodoPerformance::waiting() const {
  return _frames.empty() ||
         _playhead >= static_cast<double>(_frames.size() - 1);
}

void PhKimodoPerformance::advance(double seconds) {
  if (_frames.empty() || seconds <= 0.0)
    return;
  _playhead = std::min(_playhead + seconds / _frameTime,
                       static_cast<double>(_frames.size() - 1));
  // What has been played is let go, but for the frame playing is in.
  const auto played = static_cast<size_t>(std::floor(_playhead));
  if (played > 0) {
    _frames.erase(_frames.begin(),
                  _frames.begin() + static_cast<std::ptrdiff_t>(played));
    _playhead -= static_cast<double>(played);
  }
}

bool PhKimodoPerformance::pose(Pose &out) const {
  if (_frames.empty())
    return false;
  const auto at = static_cast<size_t>(std::floor(_playhead));
  const Frame &a = _frames[at];
  const Frame &b = _frames[std::min(at + 1, _frames.size() - 1)];
  const float t = static_cast<float>(_playhead - static_cast<double>(at));
  out.rotations.resize(a.rotations.size());
  for (size_t j = 0; j < a.rotations.size(); ++j)
    out.rotations[j] = a.rotations[j].slerp(b.rotations[j], t);
  out.root = a.root + (b.root - a.root) * t;
  return true;
}

PhBvhTake PhKimodoPerformance::last() const {
  PhBvhTake take;
  if (_frames.empty())
    return take;
  take.joints = _joints;
  take.frameTime = _frameTime;
  const Frame &frame = _frames.back();
  take.rotations = {frame.rotations};
  std::vector<PhVector3f> positions(_joints.size());
  for (size_t j = 0; j < _joints.size(); ++j)
    positions[j] = _joints[j].parent < 0 ? frame.root : _joints[j].offset;
  take.positions = {positions};
  return take;
}
