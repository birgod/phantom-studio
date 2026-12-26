#include "animation/PhAnimationClip.hpp"

#include "animation/PhAnimationValueAdapter.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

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

const PhAnimationTrack *
PhAnimationClip::findTrack(const std::string &path) const {
  return const_cast<PhAnimationClip *>(this)->findTrack(path);
}

bool PhAnimationClip::removeTrack(const std::string &path) {
  auto it =
      std::find_if(_tracks.begin(), _tracks.end(),
                   [&](const PhAnimationTrack &t) { return t.path() == path; });
  if (it == _tracks.end())
    return false;
  _tracks.erase(it);
  return true;
}

void PhAnimationClip::setKeyframe(const std::string &path,
                                  const std::string &typeName, size_t channel,
                                  const PhKeyframe &key) {
  PhAnimationTrack &tr = track(path, typeName);
  tr.channel(channel).insertKey(key);
}

bool PhAnimationClip::removeKeyframe(const std::string &path, size_t channel,
                                     double time) {
  PhAnimationTrack *tr = findTrack(path);
  if (!tr || channel >= tr->channels().size())
    return false;
  PhAnimationChannel &ch = tr->channel(channel);
  for (size_t i = 0; i < ch.keys().size(); ++i) {
    if (std::abs(ch.keys()[i].time - time) < 1e-9) {
      ch.removeKey(i);
      return true;
    }
  }
  return false;
}

void PhAnimationClip::recordValue(const std::string &path,
                                  const std::string &typeName, double time,
                                  const PhVariant &currentValue,
                                  std::optional<PhKeyInterp> interp) {
  PhAnimationTrack &tr = track(path, typeName);
  PhAnimationValueAdapter *adapter = PhAnimationAdapterRegistry::find(typeName);
  if (!adapter)
    adapter = PhAnimationAdapterRegistry::scalarFallback();
  tr.ensureChannels(static_cast<size_t>(adapter->channelCount()));

  std::vector<PhKeyframe> keys =
      adapter->keysOf(adapter->numbersOf(currentValue), time,
                      interp.value_or(adapter->recordedInterp()));
  for (size_t c = 0; c < keys.size(); ++c) {
    PhAnimationChannel &channel = tr.channel(c);
    // One already there gets the value and leads on as it did.
    if (!interp)
      for (const PhKeyframe &there : channel.keys())
        if (std::abs(there.time - time) < 1e-9) {
          keys[c].interp = there.interp;
          keys[c].ease = there.ease;
          keys[c].inTangent = there.inTangent;
          keys[c].outTangent = there.outTangent;
        }
    channel.insertKey(keys[c]);
  }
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
  PhType<PhAnimationClip>("AnimationClip")
      .module("Animation")
      .constructor<>()
      .property("tracks", &PhAnimationClip::tracks, &PhAnimationClip::setTracks)
      .property("duration", &PhAnimationClip::duration,
                &PhAnimationClip::setDuration)
      .property("frameRate", &PhAnimationClip::frameRate,
                &PhAnimationClip::setFrameRate)
      .property("loop", &PhAnimationClip::loop, &PhAnimationClip::setLoop);
}
