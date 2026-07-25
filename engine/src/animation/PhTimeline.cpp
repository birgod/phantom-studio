#include "PhTimeline.hpp"
#include "PhReflection.hpp"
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

PH_REGISTRATION {
  PhType<PhTimelineClip>("PhTimelineClip")
      .module("Phantom.Animation")
      .constructor<>()
      .property(
          "start", [](const PhTimelineClip &c) { return c.start; },
          [](PhTimelineClip &c, double v) { c.start = v; })
      .property(
          "timeScale", [](const PhTimelineClip &c) { return c.timeScale; },
          [](PhTimelineClip &c, double v) { c.timeScale = v; })
      .property(
          "duration", [](const PhTimelineClip &c) { return c.duration; },
          [](PhTimelineClip &c, double v) { c.duration = v; })
      .property(
          "animation", [](const PhTimelineClip &c) { return c.animation; },
          [](PhTimelineClip &c, const PhAnimationClip &a) { c.animation = a; })
      .property(
          "reference", [](const PhTimelineClip &c) { return c.reference; },
          [](PhTimelineClip &c, const std::string &s) { c.reference = s; });
}

PH_REGISTRATION {
  PhType<PhTimelineTrack>("PhTimelineTrack")
      .module("Phantom.Animation")
      .constructor<>()
      .begin_enum<PhTimelineTrackKind>("PhTimelineTrackKind")
      .value("Animation", PhTimelineTrackKind::Animation)
      .value("Audio", PhTimelineTrackKind::Audio)
      .value("Media", PhTimelineTrackKind::Media)
      .value("Activation", PhTimelineTrackKind::Activation)
      .value("Marker", PhTimelineTrackKind::Marker)
      .end_enum()
      .property(
          "kind",
          [](const PhTimelineTrack &t) { return static_cast<int>(t.kind); },
          [](PhTimelineTrack &t, int v) {
            t.kind = static_cast<PhTimelineTrackKind>(v);
          })
      .property_meta(PhMeta::Enum, "PhTimelineTrackKind")
      .property(
          "name", [](const PhTimelineTrack &t) { return t.name; },
          [](PhTimelineTrack &t, const std::string &s) { t.name = s; })
      .property(
          "muted", [](const PhTimelineTrack &t) { return t.muted; },
          [](PhTimelineTrack &t, bool b) { t.muted = b; })
      .property("clips", &PhTimelineTrack::getClips,
                &PhTimelineTrack::setClips);
}

PH_REGISTRATION {
  PhType<PhTimeline>("PhTimeline")
      .module("Phantom.Animation")
      .constructor<>()
      .property("tracks", &PhTimeline::getTracks, &PhTimeline::setTracks)
      .property("duration", &PhTimeline::duration, &PhTimeline::setDuration)
      .property(
          "frameRate",
          [](const PhTimeline &t) { return static_cast<int>(t.frameRate()); },
          [](PhTimeline &t, int v) {
            t.setFrameRate(static_cast<PhFrameRate>(v));
          })
      .property_meta(PhMeta::Enum, "PhFrameRate");
}
