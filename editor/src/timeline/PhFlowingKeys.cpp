#include "timeline/PhFlowingKeys.hpp"

#include "timeline/PhReplaced.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace PhFlowingKeys {

namespace {

// Two key times this close are one key.
constexpr double kKeyEpsilon = 1e-6;
constexpr const char *kFlow = "flow";

// How long a round takes, to and fro or once.
constexpr double kToAndFro = 4.0;
constexpr double kOnce = 3.0;
// What is left of a timeline has to be so long for it to flow to its end.
constexpr double kShortest = 1.0;

double scaleOf(const PhTimelineClip &clip) {
  return clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
}
double timeOf(const PhTimelineClip &clip, double local) {
  return clip.start + (local - clip.from) / scaleOf(clip);
}

// Where a clip ends that has a length of its own.
std::optional<double> endOf(const PhTimelineClip &clip) {
  if (clip.duration > 0.0)
    return clip.start + clip.duration;
  if (clip.animation.duration() > 0.0)
    return timeOf(clip, clip.animation.duration());
  return std::nullopt;
}

// Where all but these end.
double endOfOthers(const PhTimeline &timeline) {
  double end = 0.0;
  for (const PhTimelineTrack &track : timeline.tracks())
    for (const PhTimelineClip &clip : track.clips) {
      if (track.kind != PhTimelineTrackKind::Animation || endOf(clip) ||
          clip.animation.loop()) {
        end = std::max(end, clip.start + clip.footprint());
        continue;
      }
      for (const PhAnimationTrack &property : clip.animation.tracks()) {
        const auto flow = of(property);
        end = std::max(end,
                       timeOf(clip, flow ? flow->begin : property.endTime()));
      }
    }
  return end;
}

// How the property is where the timeline begins.
double firstOf(const PhTimelineClip &clip, const PhAnimationTrack &property) {
  return property.channels()[0].evaluate(
      std::max(clip.localTime(0.0), clip.from));
}

} // namespace

Way wayFor(double round, double left, double past) {
  const double size = std::abs(round);
  const double way = round < 0.0 ? -1.0 : 1.0;
  const double usual = size > 1.5 ? kToAndFro : kOnce;
  const double seconds = left < kShortest - kKeyEpsilon ? usual : left;
  // Half way between two it is always the farther one.
  const double rounds = past / size + way * (seconds / usual + 1e-4);
  double to = size * std::round(rounds);
  if ((to - past) * way < size * 0.5)
    to += way * size;
  return {seconds, to - past};
}

void note(PhAnimationTrack &property, double begin, double end, double round) {
  PhReplaced::note(property, kFlow, begin, end, {round}, {});
}

std::optional<Flow> of(const PhAnimationTrack &property) {
  if (property.channels().size() != 1)
    return std::nullopt;
  const std::vector<PhKeyframe> &keys = property.channels()[0].keys();
  if (keys.size() < 2)
    return std::nullopt;
  for (const PhReplacedKeys &what : property.replaced())
    if (what.by == kFlow && what.way.size() == 1 &&
        std::abs(what.way[0]) > 1e-3 &&
        std::abs(keys[keys.size() - 2].time - what.begin) < kKeyEpsilon &&
        std::abs(keys.back().time - what.end) < kKeyEpsilon &&
        PhReplaced::isAsPut(property, what))
      return Flow{what.begin, what.end, what.way[0]};
  return std::nullopt;
}

void forget(PhAnimationTrack &property) {
  auto all = property.replaced();
  if (std::erase_if(
          all, [](const PhReplacedKeys &what) { return what.by == kFlow; }))
    property.setReplaced(std::move(all));
}

bool fit(PhTimeline &timeline, PhKeyEdits::Keys *keys) {
  struct Found {
    size_t track, clip, property;
    Flow flow;
    double begin;                // on the timeline
    std::optional<double> until; // where its clip ends
  };
  std::vector<Found> all;
  auto tracks = timeline.tracks();
  for (size_t t = 0; t < tracks.size(); ++t)
    for (size_t c = 0; c < tracks[t].clips.size(); ++c) {
      const PhTimelineClip &clip = tracks[t].clips[c];
      if (tracks[t].kind != PhTimelineTrackKind::Animation ||
          clip.animation.loop())
        continue;
      const auto &properties = clip.animation.tracks();
      for (size_t p = 0; p < properties.size(); ++p)
        if (const auto flow = of(properties[p]))
          all.push_back(
              {t, c, p, *flow, timeOf(clip, flow->begin), endOf(clip)});
    }
  if (all.empty())
    return false;
  double end = timeline.duration();
  if (!(end > 0.0)) {
    end = endOfOthers(timeline);
    // One that has no room makes some, which those before it have then too.
    std::ranges::stable_sort(all, {}, &Found::begin);
    for (const Found &each : all)
      if (!each.until)
        end = std::max(
            end, each.begin +
                     wayFor(each.flow.round, end - each.begin, 0.0).seconds);
  }

  bool isAny = false;
  for (const Found &each : all) {
    PhTimelineClip &clip = tracks[each.track].clips[each.clip];
    auto properties = clip.animation.tracks();
    PhAnimationTrack &property = properties[each.property];
    std::vector<PhKeyframe> own = property.channels()[0].keys();
    const double now = own[own.size() - 2].value;
    const Way way =
        wayFor(each.flow.round, each.until.value_or(end) - each.begin,
               now - firstOf(clip, property));
    PhKeyframe &last = own.back();
    const double at = each.flow.begin + way.seconds * scaleOf(clip);
    if (std::abs(last.time - at) < kKeyEpsilon &&
        std::abs(last.value - (now + way.by)) < 1e-4)
      continue;
    if (keys)
      for (PhKeyEdits::Key &key : *keys)
        if (key.track == static_cast<int>(each.track) &&
            key.clip == static_cast<int>(each.clip) &&
            key.path == property.path() &&
            std::abs(key.time - last.time) < kKeyEpsilon)
          key.time = at;
    last.time = at;
    last.value = now + way.by;
    property.channel(0).setKeys(std::move(own));
    note(property, each.flow.begin, at, each.flow.round);
    clip.animation.setTracks(std::move(properties));
    clip.reachTo(at);
    isAny = true;
  }
  if (isAny)
    timeline.setTracks(std::move(tracks));
  return isAny;
}

} // namespace PhFlowingKeys
