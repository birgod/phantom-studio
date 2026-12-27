#include "timeline/PhTimelineEdits.hpp"

#include "timeline/PhMotionPresets.hpp"
#include <animation/PhTimeline.hpp>
#include <reflection/PhVariant.hpp>

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>
#include <vector>

namespace {

// Two key times this close are the same key.
constexpr double kKeyEpsilon = 1e-6;

bool validTrack(const std::vector<PhTimelineTrack> &tracks, int track) {
  return track >= 0 && track < static_cast<int>(tracks.size());
}

bool validClip(const std::vector<PhTimelineTrack> &tracks, int track,
               int clip) {
  return validTrack(tracks, track) && clip >= 0 &&
         clip <
             static_cast<int>(tracks[static_cast<size_t>(track)].clips.size());
}

PhTimelineClip *clipIn(std::vector<PhTimelineTrack> &tracks, int track,
                       int clip) {
  if (!validClip(tracks, track, clip))
    return nullptr;
  return &tracks[static_cast<size_t>(track)].clips[static_cast<size_t>(clip)];
}

// What jumps to a marker called `former` jumps to `name` now, unless another
// marker is still called that.
void followMarker(std::vector<PhTimelineTrack> &tracks,
                  const std::string &former, const std::string &name) {
  const auto forMarkers = [&](auto &&f) {
    for (auto &t : tracks)
      if (t.kind == PhTimelineTrackKind::Marker)
        for (auto &clip : t.clips)
          f(clip);
  };
  bool stillThere = false;
  forMarkers([&](const PhTimelineClip &clip) {
    stillThere |= clip.reference == former;
  });
  if (!stillThere)
    forMarkers([&](PhTimelineClip &clip) {
      if (clip.jumpTo == former)
        clip.jumpTo = name;
    });
}

std::optional<double> sameTime(size_t, double time) { return time; }

// Calls `f(channel)` for every channel of `path` in the clip's animation, or
// of every path when `path` is empty; answers whether `f` changed any. `where`
// is where that has a key go.
template <typename F>
bool forChannels(PhTimelineClip &clip, const std::string &path, F &&f,
                 const PhMotionPresets::KeyTime &where = sameTime) {
  auto tracks = clip.animation.tracks();
  bool changed = false;
  for (auto &t : tracks) {
    if (!path.empty() && t.path() != path)
      continue;
    const PhAnimationTrack was = t;
    auto channels = t.channels();
    bool any = false;
    for (auto &ch : channels)
      any |= f(ch);
    t.setChannels(std::move(channels));
    if (any)
      PhMotionPresets::follow(t, was, where);
    changed |= any;
  }
  if (changed)
    clip.animation.setTracks(std::move(tracks));
  return changed;
}

// The index of the channel's key at `time`, or -1.
int keyAt(const PhAnimationChannel &channel, double time) {
  const auto &keys = channel.keys();
  for (size_t i = 0; i < keys.size(); ++i)
    if (std::abs(keys[i].time - time) < kKeyEpsilon)
      return static_cast<int>(i);
  return -1;
}

} // namespace

namespace PhTimelineEdits {

double clipEnd(const PhTimeline &timeline, int track, int clip) {
  const auto &tracks = timeline.tracks();
  if (!validClip(tracks, track, clip))
    return 0.0;
  const auto &c =
      tracks[static_cast<size_t>(track)].clips[static_cast<size_t>(clip)];
  return c.start + c.footprint();
}

double clipsEnd(const PhTimeline &timeline) {
  double end = 0.0;
  for (const auto &track : timeline.tracks())
    for (const auto &clip : track.clips)
      end = std::max(end, clip.start + clip.footprint());
  return end;
}

double keysEnd(const PhTimeline &timeline) {
  double end = 0.0;
  for (const auto &track : timeline.tracks())
    for (const auto &clip : track.clips)
      for (const PhAnimationTrack &property : clip.animation.tracks())
        end = std::max(end,
                       clip.start +
                           (property.endTime() - clip.from) /
                               (clip.timeScale > 1e-9 ? clip.timeScale : 1.0));
  return end;
}

bool setClip(PhTimeline &timeline, int track, int clip, double start,
             double duration, const std::string &reference) {
  auto tracks = timeline.tracks();
  if (!validClip(tracks, track, clip))
    return false;
  auto &c = tracks[static_cast<size_t>(track)].clips[static_cast<size_t>(clip)];
  start = std::max(start, 0.0);
  duration = std::max(duration, 0.0);
  if (c.start == start && c.duration == duration && c.reference == reference)
    return false;
  const std::string former = std::exchange(c.reference, reference);
  c.start = start;
  c.duration = duration;
  if (former != reference && !former.empty() &&
      tracks[static_cast<size_t>(track)].kind == PhTimelineTrackKind::Marker)
    followMarker(tracks, former, reference);
  timeline.setTracks(std::move(tracks));
  return true;
}

bool hasFrom(PhTimelineTrackKind kind) {
  return kind == PhTimelineTrackKind::Audio ||
         kind == PhTimelineTrackKind::Media ||
         kind == PhTimelineTrackKind::Music ||
         kind == PhTimelineTrackKind::Timeline ||
         kind == PhTimelineTrackKind::AnimationClips;
}

bool trimClip(PhTimeline &timeline, int track, int clip, double start,
              double perSecond) {
  auto tracks = timeline.tracks();
  PhTimelineClip *c = clipIn(tracks, track, clip);
  if (!c || perSecond <= 0.0)
    return false;
  const PhTimelineTrackKind kind = tracks[static_cast<size_t>(track)].kind;
  if (!hasFrom(kind) && kind != PhTimelineTrackKind::Activation)
    return false;
  constexpr double kShortest = 0.01;
  start = std::max(start, 0.0);
  if (hasFrom(kind))
    start = std::max(start, c->start - c->from / perSecond);
  if (c->duration > 0.0)
    start = std::min(start, c->start + c->duration - kShortest);
  const double moved = start - c->start;
  if (std::abs(moved) < 1e-9)
    return false;
  c->start = start;
  if (c->duration > 0.0)
    c->duration -= moved;
  if (hasFrom(kind))
    c->from = std::max(0.0, c->from + moved * perSecond);
  timeline.setTracks(std::move(tracks));
  return true;
}

bool setClipFrom(PhTimeline &timeline, int track, int clip, double from) {
  auto tracks = timeline.tracks();
  PhTimelineClip *c = clipIn(tracks, track, clip);
  from = std::max(from, 0.0);
  if (!c || !hasFrom(tracks[static_cast<size_t>(track)].kind) ||
      c->from == from)
    return false;
  c->from = from;
  timeline.setTracks(std::move(tracks));
  return true;
}

bool setBeats(PhTimeline &timeline, double tempo, int beatsPerBar, int beatUnit,
              double firstBar) {
  const auto beats = [&] {
    return std::tuple(timeline.tempo(), timeline.beatsPerBar(),
                      timeline.beatUnit(), timeline.firstBar());
  };
  const auto before = beats();
  timeline.setTempo(tempo);
  timeline.setBeatsPerBar(beatsPerBar);
  timeline.setBeatUnit(beatUnit);
  timeline.setFirstBar(firstBar);
  return beats() != before;
}

bool setMarkerAction(PhTimeline &timeline, int track, int clip,
                     PhTimelineMarkerAction action, const std::string &jumpTo) {
  auto tracks = timeline.tracks();
  PhTimelineClip *c = clipIn(tracks, track, clip);
  if (!c ||
      tracks[static_cast<size_t>(track)].kind != PhTimelineTrackKind::Marker)
    return false;
  const std::string target =
      action == PhTimelineMarkerAction::Jump ? jumpTo : std::string();
  if (c->action == action && c->jumpTo == target)
    return false;
  c->action = action;
  c->jumpTo = target;
  timeline.setTracks(std::move(tracks));
  return true;
}

bool duplicateClip(PhTimeline &timeline, int track, int clip) {
  auto tracks = timeline.tracks();
  if (!validClip(tracks, track, clip))
    return false;
  auto &clips = tracks[static_cast<size_t>(track)].clips;
  PhTimelineClip copy = clips[static_cast<size_t>(clip)];
  copy.start += copy.footprint();
  clips.push_back(std::move(copy));
  timeline.setTracks(std::move(tracks));
  return true;
}

bool packClip(PhTimeline &timeline, int track, int clip) {
  auto tracks = timeline.tracks();
  if (!validClip(tracks, track, clip))
    return false;
  auto &clips = tracks[static_cast<size_t>(track)].clips;
  auto &moved = clips[static_cast<size_t>(clip)];

  // The clip before it is the one starting last before it does; of two that
  // start together, the one stored first.
  const PhTimelineClip *before = nullptr;
  for (size_t i = 0; i < clips.size(); ++i) {
    if (static_cast<int>(i) == clip)
      continue;
    const auto &c = clips[i];
    const bool earlier = c.start < moved.start ||
                         (c.start == moved.start && static_cast<int>(i) < clip);
    if (earlier && (!before || c.start > before->start))
      before = &c;
  }
  const double start = before ? before->start + before->footprint() : 0.0;
  if (moved.start == start)
    return false;
  moved.start = start;
  timeline.setTracks(std::move(tracks));
  return true;
}

bool renameTrack(PhTimeline &timeline, int track, const std::string &name) {
  auto tracks = timeline.tracks();
  if (!validTrack(tracks, track) ||
      tracks[static_cast<size_t>(track)].name == name)
    return false;
  tracks[static_cast<size_t>(track)].name = name;
  timeline.setTracks(std::move(tracks));
  return true;
}

bool deleteTrack(PhTimeline &timeline, int track) {
  auto tracks = timeline.tracks();
  if (!validTrack(tracks, track))
    return false;
  tracks.erase(tracks.begin() + track);
  timeline.setTracks(std::move(tracks));
  return true;
}

bool moveTrack(PhTimeline &timeline, int track, int to) {
  auto tracks = timeline.tracks();
  if (!validTrack(tracks, track) || !validTrack(tracks, to) || track == to)
    return false;
  PhTimelineTrack moved = std::move(tracks[static_cast<size_t>(track)]);
  tracks.erase(tracks.begin() + track);
  tracks.insert(tracks.begin() + to, std::move(moved));
  timeline.setTracks(std::move(tracks));
  return true;
}

bool setClipSpeed(PhTimeline &timeline, int track, int clip, double speed) {
  auto tracks = timeline.tracks();
  if (!validTrack(tracks, track) || speed <= 0.0)
    return false;
  auto &clips = tracks[static_cast<size_t>(track)].clips;
  if (clip < 0 || clip >= static_cast<int>(clips.size()) ||
      clips[static_cast<size_t>(clip)].timeScale == speed)
    return false;
  clips[static_cast<size_t>(clip)].timeScale = speed;
  timeline.setTracks(std::move(tracks));
  return true;
}

bool setClipFades(PhTimeline &timeline, int track, int clip, double fadeIn,
                  double fadeOut) {
  auto tracks = timeline.tracks();
  if (!validTrack(tracks, track))
    return false;
  auto &clips = tracks[static_cast<size_t>(track)].clips;
  if (clip < 0 || clip >= static_cast<int>(clips.size()))
    return false;
  PhTimelineClip &edited = clips[static_cast<size_t>(clip)];
  const double length = edited.footprint();
  fadeIn = std::clamp(fadeIn, 0.0, length);
  fadeOut = std::clamp(fadeOut, 0.0, length);
  if (edited.fadeIn == fadeIn && edited.fadeOut == fadeOut)
    return false;
  edited.fadeIn = fadeIn;
  edited.fadeOut = fadeOut;
  timeline.setTracks(std::move(tracks));
  return true;
}

bool setTrackRecord(PhTimeline &timeline, int track, bool record) {
  auto tracks = timeline.tracks();
  if (!validTrack(tracks, track))
    return false;
  auto &t = tracks[static_cast<size_t>(track)];
  if (t.kind != PhTimelineTrackKind::Animation || t.record == record)
    return false;
  t.record = record;
  timeline.setTracks(std::move(tracks));
  return true;
}

bool setTrackTarget(PhTimeline &timeline, int track,
                    const std::string &target) {
  auto tracks = timeline.tracks();
  if (!validTrack(tracks, track) ||
      tracks[static_cast<size_t>(track)].target == target)
    return false;
  tracks[static_cast<size_t>(track)].target = target;
  timeline.setTracks(std::move(tracks));
  return true;
}

// ── Keys ────────────────────────────────────────────────────────────────────

int clipForKey(const PhTimeline &timeline, int track, double time) {
  const auto &tracks = timeline.tracks();
  if (!validTrack(tracks, track))
    return -1;
  return tracks[static_cast<size_t>(track)].clipForKey(time);
}

bool addKey(PhTimeline &timeline, int track, double time,
            const std::string &path, const std::string &typeName,
            const PhVariant &value) {
  auto tracks = timeline.tracks();
  if (!validTrack(tracks, track) || path.empty() || !value.isValid())
    return false;
  auto &target = tracks[static_cast<size_t>(track)];
  if (target.kind != PhTimelineTrackKind::Animation)
    return false;
  time = std::max(time, 0.0);

  auto &clip = target.clipToKeyAt(time);
  const PhAnimationTrack *property = clip.animation.findTrack(path);
  const PhAnimationTrack was = property ? *property : PhAnimationTrack();
  clip.animation.recordValue(path, typeName,
                             std::max(0.0, clip.localTime(time)), value);
  PhMotionPresets::follow(*clip.animation.findTrack(path), was, sameTime);
  timeline.setTracks(std::move(tracks));
  return true;
}

bool setKeyInterp(PhTimeline &timeline, int track, int clip,
                  const std::string &path, double time, PhKeyInterp interp,
                  const std::optional<PhKeyEase> &ease) {
  auto tracks = timeline.tracks();
  PhTimelineClip *c = clipIn(tracks, track, clip);
  if (!c)
    return false;
  const bool changed = forChannels(*c, path, [&](PhAnimationChannel &ch) {
    const int i = keyAt(ch, time);
    if (i < 0)
      return false;
    PhKeyframe key = ch.keys()[static_cast<size_t>(i)];
    if (key.interp == interp && (!ease || key.ease == *ease))
      return false;
    key.interp = interp;
    key.ease = ease.value_or(key.ease);
    ch.insertKey(key);
    return true;
  });
  if (changed)
    timeline.setTracks(std::move(tracks));
  return changed;
}

bool setKeyHandles(PhTimeline &timeline, int track, int clip,
                   const std::string &path, int channel, double time,
                   const PhVector2f &leave, const PhVector2f &arrive) {
  auto tracks = timeline.tracks();
  PhTimelineClip *c = clipIn(tracks, track, clip);
  if (!c || path.empty())
    return false;
  int seen = 0;
  const bool changed = forChannels(*c, path, [&](PhAnimationChannel &ch) {
    const int i = seen++ == channel ? keyAt(ch, time) : -1;
    if (i < 0)
      return false;
    PhKeyframe key = ch.keys()[static_cast<size_t>(i)];
    // Time only goes forward.
    const auto across = [](const PhVector2f &handle) {
      return PhVector2f(std::clamp(handle.x(), 0.0f, 1.0f), handle.y());
    };
    key.interp = PhKeyInterp::Handles;
    key.ease.leave = across(leave);
    key.ease.arrive = across(arrive);
    ch.insertKey(key);
    return true;
  });
  if (changed)
    timeline.setTracks(std::move(tracks));
  return changed;
}

bool moveChannelKey(PhTimeline &timeline, int track, int clip,
                    const std::string &path, int channel, double from,
                    double to, double value) {
  auto tracks = timeline.tracks();
  PhTimelineClip *c = clipIn(tracks, track, clip);
  if (!c || path.empty())
    return false;
  to = std::max(to, 0.0);
  const bool within = c->reaches(from);
  int seen = 0;
  const auto where = [&](size_t of, double time) {
    return std::optional(static_cast<int>(of) == channel &&
                                 std::abs(time - from) < kKeyEpsilon
                             ? to
                             : time);
  };
  const auto move = [&](PhAnimationChannel &ch) {
    if (seen++ != channel)
      return false;
    const int i = keyAt(ch, from);
    if (i < 0)
      return false;
    PhKeyframe key = ch.keys()[static_cast<size_t>(i)];
    if (std::abs(key.time - to) < kKeyEpsilon && key.value == value)
      return false;
    ch.removeKey(static_cast<size_t>(i));
    key.time = to;
    key.value = value;
    ch.insertKey(key);
    return true;
  };
  const bool changed = forChannels(*c, path, move, where);
  if (changed && within)
    c->reachTo(to);
  if (changed)
    timeline.setTracks(std::move(tracks));
  return changed;
}

bool removeProperty(PhTimeline &timeline, int track, const std::string &path) {
  auto tracks = timeline.tracks();
  if (!validTrack(tracks, track))
    return false;
  bool changed = false;
  for (auto &clip : tracks[static_cast<size_t>(track)].clips)
    changed |= clip.animation.removeTrack(path);
  if (changed)
    timeline.setTracks(std::move(tracks));
  return changed;
}

} // namespace PhTimelineEdits
