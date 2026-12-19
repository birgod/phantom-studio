#include "animation/PhAnimationClip.hpp"

#include "animation/PhAnimationValueAdapter.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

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
  const int n = adapter->channelCount();
  tr.ensureChannels(static_cast<size_t>(n));

  std::array<double, 8> comps{};
  adapter->decompose(currentValue,
                     std::span<double>(comps.data(), static_cast<size_t>(n)));
  const PhKeyInterp leads = interp.value_or(adapter->recordedInterp());
  for (int c = 0; c < n; ++c)
    tr.channel(static_cast<size_t>(c))
        .insertKey(PhKeyframe(time, comps[static_cast<size_t>(c)], leads));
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
      .property(
          "frameRate",
          [](const PhAnimationClip &c) {
            return static_cast<int>(c.frameRate());
          },
          [](PhAnimationClip &c, int v) {
            c.setFrameRate(static_cast<PhFrameRate>(v));
          })
      .meta(PhMeta::Enum, "FrameRate")
      .property("loop", &PhAnimationClip::loop, &PhAnimationClip::setLoop);
}
