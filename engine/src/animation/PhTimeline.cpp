#include "PhTimeline.hpp"
#include <algorithm>

double PhTimelineClip::footprint() const {
  if (duration > 0.0)
    return duration;
  const double scale = timeScale > 1e-9 ? timeScale : 1.0;
  return animation.effectiveDuration() / scale;
}

double PhTimelineClip::localTime(double time) const {
  const double scale = timeScale > 1e-9 ? timeScale : 1.0;
  return (time - start) * scale;
}

bool PhTimelineClip::activeAt(double time) const {
  if (time < start - 1e-9)
    return false;
  const double fp = footprint();
  return fp <= 0.0 || time <= start + fp + 1e-9;
}

PhTimelineTrack &PhTimeline::addTrack(PhTimelineTrackKind kind,
                                      std::string name) {
  PhTimelineTrack track;
  track.kind = kind;
  track.name = std::move(name);
  _tracks.push_back(std::move(track));
  return _tracks.back();
}

double PhTimeline::effectiveDuration() const {
  if (_duration > 0.0)
    return _duration;
  double end = 0.0;
  for (const auto &track : _tracks)
    for (const auto &clip : track.clips)
      end = std::max(end, clip.start + clip.footprint());
  return end;
}

std::vector<PhTimeline::Sample> PhTimeline::sampleAll(double time) const {
  std::vector<Sample> out;
  auto upsert = [&](const std::string &path, PhVariant value) {
    for (auto &s : out) {
      if (s.path == path) {
        s.value = std::move(value);
        return;
      }
    }
    out.push_back({path, std::move(value)});
  };

  for (const auto &track : _tracks) {
    if (track.muted || track.kind != PhTimelineTrackKind::Animation)
      continue;
    for (const auto &clip : track.clips) {
      if (!clip.activeAt(time))
        continue;
      for (auto &s : clip.animation.sampleAll(clip.localTime(time)))
        upsert(s.path, s.value);
    }
  }
  return out;
}
