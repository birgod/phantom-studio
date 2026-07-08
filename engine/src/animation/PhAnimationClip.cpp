#include "PhAnimationClip.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <cmath>

PhAnimationTrack &PhAnimationClip::track(const std::string &path,
                                         const std::string &typeName) {
  for (auto &t : _tracks)
    if (t.path() == path)
      return t;
  _tracks.emplace_back(path, typeName);
  return _tracks.back();
}

PhAnimationTrack *PhAnimationClip::findTrack(const std::string &path) {
  for (auto &t : _tracks)
    if (t.path() == path)
      return &t;
  return nullptr;
}

double PhAnimationClip::effectiveDuration() const {
  if (_duration > 0.0)
    return _duration;
  double end = 0.0;
  for (const auto &t : _tracks)
    end = std::max(end, t.endTime());
  return end;
}

double PhAnimationClip::mapTime(double time) const {
  const double dur = effectiveDuration();
  if (dur <= 0.0)
    return 0.0;
  if (!_loop)
    return std::clamp(time, 0.0, dur);
  double wrapped = std::fmod(time, dur);
  if (wrapped < 0.0)
    wrapped += dur;
  return wrapped;
}

std::vector<PhAnimationClip::Sample>
PhAnimationClip::sampleAll(double time) const {
  const double t = mapTime(time);
  std::vector<Sample> out;
  out.reserve(_tracks.size());
  for (const auto &track : _tracks) {
    if (track.empty())
      continue;
    out.push_back({track.path(), track.sample(t)});
  }
  return out;
}

PH_REGISTRATION {
  PhType<PhAnimationClip>("PhAnimationClip")
      .constructor<>()
      .property("tracks", &PhAnimationClip::getTracks,
                &PhAnimationClip::setTracks)
      .property("duration", &PhAnimationClip::duration,
                &PhAnimationClip::setDuration)
      .property(
          "frameRate",
          [](const PhAnimationClip &c) {
            return static_cast<int>(c.frameRate());
          },
          [](PhAnimationClip &c, int v) {
            c.setFrameRate(static_cast<PhFrameRate>(v));
          })
      .property_meta("enum", "PhFrameRate")
      .property("loop", &PhAnimationClip::loop, &PhAnimationClip::setLoop);
}
