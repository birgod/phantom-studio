#include "animation/PhAnimationMix.hpp"

#include "animation/PhAnimationValueAdapter.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace {
constexpr double kNoSay = 1e-6;
} // namespace

PhAnimationMix::PhAnimationMix(Clip clip) {
  if (clip)
    _parts.push_back({std::move(clip), 1.0});
}

PhAnimationMix::PhAnimationMix(std::vector<Part> parts)
    : _parts(std::move(parts)) {
  std::erase_if(_parts, [](const Part &part) { return !part.clip; });
}

bool PhAnimationMix::isOfTheClipsOf(const PhAnimationMix &other) const {
  return std::ranges::equal(_parts, other._parts, {}, &Part::clip, &Part::clip);
}

double PhAnimationMix::length() const {
  // A pose has none, and does not make the others shorter.
  double length = 0.0;
  double total = 0.0;
  for (const Part &part : _parts)
    if (const double its = part.clip->effectiveDuration();
        its > 0.0 && part.weight > kNoSay) {
      length += its * part.weight;
      total += part.weight;
    }
  return total > 0.0 ? length / total : 0.0;
}

bool PhAnimationMix::loop() const {
  return std::ranges::any_of(_parts, [](const Part &part) {
    return part.weight > kNoSay && part.clip->loop();
  });
}

std::vector<PhAnimationMix::Sample> PhAnimationMix::sample(double time) const {
  std::vector<Sample> samples;
  if (_parts.size() == 1) {
    const PhAnimationClip &clip = *_parts.front().clip;
    const double at = clip.mapTime(time);
    samples.reserve(clip.tracks().size());
    for (const PhAnimationTrack &track : clip.tracks())
      if (!track.empty())
        samples.push_back({&track, track.sample(at)});
    return samples;
  }

  const double seconds = length();
  double through = seconds > 0.0 ? time / seconds : 0.0;
  if (loop())
    through -= std::floor(through);
  through = std::clamp(through, 0.0, 1.0);
  struct Mixed {
    size_t index;
    double weight;
  };
  std::unordered_map<std::string_view, Mixed> byPath;
  for (const Part &part : _parts) {
    if (part.weight <= kNoSay)
      continue;
    const double at = through * part.clip->effectiveDuration();
    for (const PhAnimationTrack &track : part.clip->tracks()) {
      if (track.empty())
        continue;
      PhVariant value = track.sample(at);
      if (!value.isValid())
        continue;
      const auto [it, isNew] =
          byPath.try_emplace(track.path(), Mixed{samples.size(), part.weight});
      if (isNew) {
        samples.push_back({&track, std::move(value)});
        continue;
      }
      auto &[index, weight] = it->second;
      Sample &mixed = samples[index];
      if (mixed.track->typeName() != track.typeName())
        continue;
      weight += part.weight;
      mixed.value =
          track.adapter()->blend(mixed.value, value, part.weight / weight);
    }
  }
  return samples;
}
