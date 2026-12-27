#include "animation/PhTimeline.hpp"

#include "audio/PhMusicalClock.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

double PhTimelineClip::footprint() const {
  if (duration > 0.0)
    return duration;
  const double scale = timeScale > 1e-9 ? timeScale : 1.0;
  return animation.effectiveDuration() / scale;
}

double PhTimelineClip::localTime(double time) const {
  const double scale = timeScale > 1e-9 ? timeScale : 1.0;
  return from + (time - start) * scale;
}

bool PhTimelineClip::activeAt(double time) const {
  if (time < start - 1e-9)
    return false;
  const double fp = footprint();
  return fp <= 0.0 || time <= start + fp + 1e-9;
}

namespace {
// Two key times this close are the same key.
constexpr double kKeyEpsilon = 1e-6;
} // namespace

bool PhTimelineClip::reaches(double local) const {
  return (duration <= 0.0 ||
          local <= localTime(start + duration) + kKeyEpsilon) &&
         (animation.duration() <= 0.0 ||
          local <= animation.duration() + kKeyEpsilon);
}

void PhTimelineClip::reachTo(double local) {
  const double scale = timeScale > 1e-9 ? timeScale : 1.0;
  if (duration > 0.0)
    duration = std::max(duration, (local - from) / scale);
  if (animation.duration() > 0.0)
    animation.setDuration(std::max(animation.duration(), local));
}

std::vector<PhTimelineTrack::Shown>
PhTimelineTrack::shownAt(double time) const {
  const auto endOf = [](const PhTimelineClip &clip) {
    const double length = clip.footprint();
    return length > 0.0 ? clip.start + length
                        : std::numeric_limits<double>::infinity();
  };
  std::vector<Shown> shown;
  for (const PhTimelineClip &clip : clips)
    if (clip.activeAt(time))
      shown.push_back({&clip, 1.0});
  std::ranges::stable_sort(shown, {},
                           [](const Shown &each) { return each.clip->start; });
  for (auto &[clip, weight] : shown) {
    const double end = endOf(*clip);
    double fadeIn = clip->fadeIn;
    double fadeOut = clip->fadeOut;
    for (const PhTimelineClip &other : clips) {
      const double otherEnd = endOf(other);
      if (other.start < clip->start && otherEnd > clip->start && otherEnd < end)
        fadeIn = std::max(fadeIn, otherEnd - clip->start);
      if (other.start > clip->start && other.start < end && otherEnd > end)
        fadeOut = 0.0; // the other comes in over it
    }
    if (fadeIn > 0.0)
      weight = std::min(weight, (time - clip->start) / fadeIn);
    if (fadeOut > 0.0)
      weight = std::min(weight, (end - time) / fadeOut);
    weight = std::max(weight, 0.0);
  }
  return shown;
}

bool PhTimelineTrack::keys(const std::string &path) const {
  return kind == PhTimelineTrackKind::Animation &&
         std::ranges::any_of(clips, [&](const PhTimelineClip &clip) {
           return std::ranges::any_of(
               clip.animation.tracks(),
               [&](const PhAnimationTrack &t) { return t.path() == path; });
         });
}

int PhTimelineTrack::clipForKey(double time) const {
  int before = -1;
  for (size_t i = 0; i < clips.size(); ++i) {
    const auto &c = clips[i];
    if (time < c.start - kKeyEpsilon)
      continue;
    const double fp = c.footprint();
    if (fp <= 0.0 || time <= c.start + fp + kKeyEpsilon)
      return static_cast<int>(i);
    if (before < 0 || c.start > clips[static_cast<size_t>(before)].start)
      before = static_cast<int>(i);
  }
  return before;
}

PhTimelineClip &PhTimelineTrack::clipToKeyAt(double time) {
  time = std::max(time, 0.0);
  int index = clipForKey(time);
  if (index < 0 && clips.empty()) {
    // From the start, its length unset, so it reaches as far as its keys do.
    clips.emplace_back();
    index = 0;
  } else if (index < 0) {
    index = 0;
    for (size_t i = 1; i < clips.size(); ++i)
      if (clips[i].start < clips[static_cast<size_t>(index)].start)
        index = static_cast<int>(i);
    auto &first = clips[static_cast<size_t>(index)];
    const double earlier = first.start - time;
    const double shift =
        first.localTime(first.start + earlier) - first.localTime(first.start);
    auto animated = first.animation.tracks();
    for (PhAnimationTrack &track : animated) {
      auto channels = track.channels();
      for (PhAnimationChannel &channel : channels) {
        auto moved = channel.keys();
        for (PhKeyframe &key : moved)
          key.time += shift;
        channel.setKeys(std::move(moved));
      }
      track.setChannels(std::move(channels));
    }
    first.animation.setTracks(std::move(animated));
    if (first.duration > 0.0)
      first.duration += earlier;
    if (first.animation.duration() > 0.0)
      first.animation.setDuration(first.animation.duration() + shift);
    first.start = time;
  }
  auto &clip = clips[static_cast<size_t>(index)];
  clip.reachTo(clip.localTime(time));
  return clip;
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

void PhTimeline::setTempo(double tempo) {
  if (!std::isfinite(tempo))
    return;
  _tempo = tempo > 0.0 ? std::clamp(tempo, PhMusicalClock::kSlowest,
                                    PhMusicalClock::kFastest)
                       : 0.0;
}

void PhTimeline::setBeatsPerBar(int beats) {
  _beatsPerBar = std::clamp(beats, 1, 64);
}

void PhTimeline::setBeatUnit(int unit) { _beatUnit = std::clamp(unit, 1, 64); }

void PhTimeline::setFirstBar(double seconds) {
  if (std::isfinite(seconds))
    _firstBar = std::max(seconds, 0.0);
}

std::optional<double> PhTimeline::markerTime(const std::string &name) const {
  std::optional<double> first;
  for (const auto &track : _tracks)
    if (track.kind == PhTimelineTrackKind::Marker)
      for (const auto &clip : track.clips)
        if (clip.reference == name && (!first || clip.start < *first))
          first = clip.start;
  return first;
}

namespace {

// A track's clips at `time` into `out`, a later sample of a path replacing an
// earlier one.
void sampleInto(const PhTimelineTrack &track, double time,
                std::vector<PhTimeline::Sample> &out) {
  for (const auto &clip : track.clips) {
    if (!clip.activeAt(time))
      continue;
    for (auto &s : clip.animation.sampleAll(clip.localTime(time))) {
      auto it = std::find_if(out.begin(), out.end(),
                             [&](const auto &o) { return o.path == s.path; });
      if (it != out.end())
        it->value = std::move(s.value);
      else
        out.push_back(std::move(s));
    }
  }
}

} // namespace

std::vector<PhTimeline::Sample> PhTimeline::sampleTrack(size_t track,
                                                        double time) const {
  std::vector<Sample> out;
  if (track < _tracks.size() && !_tracks[track].muted &&
      _tracks[track].kind == PhTimelineTrackKind::Animation)
    sampleInto(_tracks[track], time, out);
  return out;
}

std::vector<PhTimeline::Ended>
PhTimeline::sampleEnded(size_t track, double since, double time) const {
  std::vector<Ended> out;
  if (track >= _tracks.size() || _tracks[track].muted ||
      _tracks[track].kind != PhTimelineTrackKind::Animation)
    return out;
  for (const auto &clip : _tracks[track].clips) {
    const double end = clip.start + clip.footprint();
    if (time < clip.start || clip.activeAt(time) || end <= since)
      continue;
    // One that goes round is at its beginning again at the very end.
    const double last = clip.animation.loop() ? end - 1e-9 : end;
    for (auto &sample : clip.animation.sampleAll(clip.localTime(last))) {
      const auto it = std::ranges::find(out, sample.path, &Ended::path);
      if (it == out.end())
        out.push_back({std::move(sample), end});
      else if (it->end <= end)
        *it = {std::move(sample), end};
    }
  }
  return out;
}

PH_REGISTRATION {
  PhType<PhTimelineClip>("TimelineClip")
      .module("Animation")
      .constructor<>()
      .beginEnum<PhTimelineMarkerAction>("TimelineMarkerAction")
      .value("None", PhTimelineMarkerAction::None)
      .value("Pause", PhTimelineMarkerAction::Pause)
      .value("Jump", PhTimelineMarkerAction::Jump)
      .endEnum()
      .property("start", &PhTimelineClip::start)
      .property("timeScale", &PhTimelineClip::timeScale)
      .property("duration", &PhTimelineClip::duration)
      .property("from", &PhTimelineClip::from)
      .meta(PhMeta::Description,
            "Where in what it plays the clip begins, in seconds: how much is "
            "cut off its front.")
      .property("animation", &PhTimelineClip::animation)
      .property("reference", &PhTimelineClip::reference)
      .property("action", &PhTimelineClip::action)
      .meta(PhMeta::Description,
            "Of a marker: what the timeline does as it plays up to it. Not "
            "where it is started on it, nor while it follows a timecode.")
      .property("jumpTo", &PhTimelineClip::jumpTo)
      .meta(PhMeta::Description, "The name of the marker a Jump goes on from.")
      .property("fadeIn", &PhTimelineClip::fadeIn)
      .meta(PhMeta::Description,
            "Of a scene: the seconds all it plays comes in over, from the "
            "beginning of the clip. Two that cross are as loud together as "
            "each alone. Of an animation clip: those it comes in over what is "
            "there without it.")
      .property("fadeOut", &PhTimelineClip::fadeOut)
      .meta(PhMeta::Description,
            "Of a scene or an animation clip: the seconds it goes out over, up "
            "to the end of the clip.");
}

PH_REGISTRATION {
  PhType<PhTimelineTrack>("TimelineTrack")
      .module("Animation")
      .constructor<>()
      .beginEnum<PhTimelineTrackKind>("TimelineTrackKind")
      .value("Animation", PhTimelineTrackKind::Animation)
      .value("Audio", PhTimelineTrackKind::Audio)
      .value("Media", PhTimelineTrackKind::Media)
      .value("Activation", PhTimelineTrackKind::Activation)
      .value("Marker", PhTimelineTrackKind::Marker)
      .value("Music", PhTimelineTrackKind::Music)
      .value("Timeline", PhTimelineTrackKind::Timeline)
      .value("Scene", PhTimelineTrackKind::Scene)
      .value("AnimationClips", PhTimelineTrackKind::AnimationClips)
      .endEnum()
      .property("kind", &PhTimelineTrack::kind)
      .property("name", &PhTimelineTrack::name)
      .property("muted", &PhTimelineTrack::muted)
      .property("target", &PhTimelineTrack::target)
      .property("record", &PhTimelineTrack::record)
      .meta(PhMeta::Description,
            "Of an Animation track: whether a timeline that is recording takes "
            "down what its target does.")
      .property("clips", &PhTimelineTrack::clips);
}

PH_REGISTRATION {
  PhType<PhTimeline>("Timeline")
      .module("Animation")
      .constructor<>()
      .property("tracks", &PhTimeline::tracks, &PhTimeline::setTracks)
      .property("duration", &PhTimeline::duration, &PhTimeline::setDuration)
      .property("frameRate", &PhTimeline::frameRate, &PhTimeline::setFrameRate)
      .property("tempo", &PhTimeline::tempo, &PhTimeline::setTempo)
      .meta(PhMeta::Description,
            "Quarter notes a minute of the music it is arranged to, for its "
            "ruler to show bars and beats; 0 for none. It sets no clock.")
      .property("beatsPerBar", &PhTimeline::beatsPerBar,
                &PhTimeline::setBeatsPerBar)
      .property("beatUnit", &PhTimeline::beatUnit, &PhTimeline::setBeatUnit)
      .meta(PhMeta::Description,
            "The note a beat is: 4 a quarter, 8 an eighth.")
      .property("firstBar", &PhTimeline::firstBar, &PhTimeline::setFirstBar)
      .meta(PhMeta::Description, "Where the first bar begins, in seconds.");
}
