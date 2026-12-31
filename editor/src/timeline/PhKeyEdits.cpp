#include "timeline/PhKeyEdits.hpp"

#include "timeline/PhFlowingKeys.hpp"
#include "timeline/PhMotionPresets.hpp"
#include "timeline/PhReplaced.hpp"
#include "timeline/PhTimelineEdits.hpp"
#include <animation/PhAnimationValueAdapter.hpp>
#include <reflection/PhReflection.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <utility>

namespace PhKeyEdits {

namespace {

// Two key times this close are the same key.
constexpr double kKeyEpsilon = 1e-6;
constexpr const char *kKeysKey = "phantomKeys";

double scaleOf(const PhTimelineClip &clip) {
  return clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
}

// The clip a key is in; null when there is none.
template <typename Tracks> auto *clipOf(Tracks &tracks, const Key &key) {
  using Clip = std::remove_reference_t<decltype(tracks[0].clips[0])>;
  if (key.track < 0 || key.track >= static_cast<int>(tracks.size()) ||
      key.clip < 0)
    return static_cast<Clip *>(nullptr);
  auto &clips = tracks[static_cast<size_t>(key.track)].clips;
  return key.clip < static_cast<int>(clips.size())
             ? &clips[static_cast<size_t>(key.clip)]
             : nullptr;
}

// Takes the keys out of the timeline. `taken(key, channel, frame)` for each,
// `channel` counted in the property.
template <typename F>
bool take(std::vector<PhTimelineTrack> &tracks, const Keys &keys, F &&taken) {
  bool any = false;
  for (const Key &key : keys) {
    PhTimelineClip *clip = clipOf(tracks, key);
    PhAnimationTrack *property =
        clip ? clip->animation.findTrack(key.path) : nullptr;
    if (!property)
      continue;
    for (size_t c = 0; c < property->channels().size(); ++c) {
      PhAnimationChannel &channel = property->channel(c);
      const auto at =
          std::ranges::find_if(channel.keys(), [&](const PhKeyframe &frame) {
            return std::abs(frame.time - key.time) < kKeyEpsilon;
          });
      if (at == channel.keys().end())
        continue;
      const PhKeyframe frame = *at;
      channel.removeKey(static_cast<size_t>(at - channel.keys().begin()));
      taken(key, c, frame);
      any = true;
    }
  }
  return any;
}

// The keys of one property of a clip.
struct OfProperty {
  Key first;
  std::vector<double> times;
};
template <typename Properties> auto findOf(Properties &all, const Key &key) {
  return std::ranges::find_if(all, [&](const OfProperty &each) {
    return each.first.track == key.track && each.first.clip == key.clip &&
           each.first.path == key.path;
  });
}

// In the order they first come in.
std::vector<OfProperty> byProperty(const Keys &keys) {
  std::vector<OfProperty> all;
  for (const Key &key : keys) {
    auto of = findOf(all, key);
    if (of == all.end())
      of = all.insert(of, {key, {}});
    of->times.push_back(key.time);
  }
  return all;
}

// The slopes of a key whose time goes by `rate` times as fast.
PhKeyframe atRate(PhKeyframe frame, double rate) {
  frame.inTangent *= rate;
  frame.outTangent *= rate;
  return frame;
}

// Puts each key where `timeOf(key, clip)` says, by the clip's own time, and has
// its slopes as steep as `rate` makes them. `keys` are then where they are.
template <typename F>
bool place(PhTimeline &timeline, Keys &keys, double rate, F &&timeOf) {
  auto tracks = timeline.tracks();
  const auto placed = [&](const Key &key) {
    return std::max(0.0, timeOf(key, *clipOf(tracks, key)));
  };
  if (std::ranges::none_of(keys, [&](const Key &key) {
        return clipOf(tracks, key) &&
               std::abs(placed(key) - key.time) >= kKeyEpsilon;
      }))
    return false;

  struct Property : OfProperty {
    bool goes = false;
    std::optional<std::vector<double>> placed; // what motions of it keyed
  };
  std::vector<Property> properties;
  for (const Key &key : keys) {
    if (!clipOf(tracks, key))
      continue;
    auto of = findOf(properties, key);
    if (of == properties.end())
      of = properties.insert(of, {{key, {}}});
    of->times.push_back(key.time);
    of->goes = of->goes || std::abs(placed(key) - key.time) >= kKeyEpsilon;
  }
  const auto whereOf = [&](const Key &key) {
    return [&, at = key](double time) mutable {
      at.time = time;
      return placed(at);
    };
  };
  // A motion that was put there goes by itself, and leaves what it is upon.
  for (Property &each : properties) {
    PhTimelineClip &clip = *clipOf(tracks, each.first);
    PhAnimationTrack *property = clip.animation.findTrack(each.first.path);
    if (!property || !each.goes)
      continue;
    const bool within = std::ranges::all_of(
        each.times, [&](double time) { return clip.reaches(time); });
    each.placed = PhMotionPresets::moveAlong(
        *property, each.times, scaleOf(clip), whereOf(each.first));
    if (each.placed && within && !each.placed->empty())
      clip.reachTo(each.placed->back());
  }
  Keys others;
  for (const Key &key : keys)
    if (const auto of = findOf(properties, key);
        of != properties.end() && !of->placed)
      others.push_back(key);
  const auto before = tracks;

  // All are taken out before the first is put back, which may be where another
  // of them was.
  struct Taken {
    Key key;
    size_t channel;
    PhKeyframe frame;
    bool within; // its clip, which it stays in
  };
  std::vector<Taken> all;
  if (!take(tracks, others,
            [&](const Key &key, size_t channel, const PhKeyframe &frame) {
              all.push_back({key, channel, atRate(frame, rate),
                             clipOf(tracks, key)->reaches(frame.time)});
            }) &&
      others.size() == keys.size())
    return false;
  for (Taken &each : all) {
    each.frame.time = placed(each.key);
    PhTimelineClip &clip = *clipOf(tracks, each.key);
    if (each.within)
      clip.reachTo(each.frame.time);
    PhAnimationChannel &channel =
        clip.animation.findTrack(each.key.path)->channel(each.channel);
    for (size_t i = channel.keys().size(); i-- > 0;)
      if (std::abs(channel.keys()[i].time - each.frame.time) < kKeyEpsilon)
        channel.removeKey(i);
    channel.insertKey(each.frame);
  }
  // With all the keys there are from one to another go the motions that are
  // there, and what they replaced.
  for (const Property &each : properties) {
    PhAnimationTrack *property =
        clipOf(tracks, each.first)->animation.findTrack(each.first.path);
    if (!property || !each.goes || each.placed || property->replaced().empty())
      continue;
    const PhAnimationTrack &was =
        *clipOf(before, each.first)->animation.findTrack(each.first.path);
    const auto [from, to] = std::ranges::minmax(each.times);
    const bool isWhole =
        std::ranges::all_of(was.channels(), [&](const auto &channel) {
          return std::ranges::all_of(
              channel.keys(), [&](const PhKeyframe &frame) {
                return frame.time < from - kKeyEpsilon ||
                       frame.time > to + kKeyEpsilon ||
                       std::ranges::any_of(each.times, [&](double time) {
                         return std::abs(frame.time - time) < kKeyEpsilon;
                       });
              });
        });
    if (isWhole)
      property->setReplaced(PhReplaced::carried(was, *property, from, to, rate,
                                                whereOf(each.first)));
    const std::vector<double> &times = each.times;
    PhMotionPresets::follow(
        *property, was,
        [&, where = whereOf(each.first)](size_t, double time) mutable {
          const bool goes = std::ranges::any_of(times, [&](double other) {
            return std::abs(other - time) < kKeyEpsilon;
          });
          return std::optional(goes ? where(time) : time);
        });
    // What is to go faster or slower does not go by the end any more.
    if (rate != 1.0)
      PhFlowingKeys::forget(*property);
  }
  Keys moved;
  for (const Key &key : keys) {
    const auto of = findOf(properties, key);
    if (of == properties.end() || !of->placed) {
      moved.push_back(key);
      if (of != properties.end())
        moved.back().time = placed(key);
    } else if (key == of->first) {
      for (const double time : *of->placed)
        moved.push_back({key.track, key.clip, key.path, time});
    }
  }
  keys = std::move(moved);
  timeline.setTracks(std::move(tracks));
  return true;
}

} // namespace

bool move(PhTimeline &timeline, Keys &keys, double by) {
  for (const Key &key : keys)
    if (const auto *clip = clipOf(timeline.tracks(), key))
      by = std::max(by, -key.time / scaleOf(*clip));
  return place(timeline, keys, 1.0,
               [by](const Key &key, const PhTimelineClip &clip) {
                 return key.time + by * scaleOf(clip);
               });
}

bool raise(PhTimeline &timeline, const Keys &keys, int track,
           const std::string &path, size_t channel, double by) {
  if (!std::isfinite(by) || by == 0.0)
    return false;
  auto tracks = timeline.tracks();
  bool any = false;
  for (const Key &key : keys) {
    if (key.track != track || key.path != path)
      continue;
    PhTimelineClip *clip = clipOf(tracks, key);
    PhAnimationTrack *property =
        clip ? clip->animation.findTrack(path) : nullptr;
    if (!property || channel >= property->channels().size() ||
        (property->adapter() && property->adapter()->isWhole()))
      continue;
    const PhAnimationTrack was = *property;
    PhAnimationChannel &of = property->channel(channel);
    for (PhKeyframe frame : std::vector(of.keys()))
      if (std::abs(frame.time - key.time) < kKeyEpsilon) {
        frame.value += by;
        of.insertKey(frame);
        any = true;
      }
    PhMotionPresets::follow(*property, was, [](size_t, double time) {
      return std::optional(time);
    });
  }
  if (any)
    timeline.setTracks(std::move(tracks));
  return any;
}

bool stretch(PhTimeline &timeline, Keys &keys, double about, double by) {
  if (!std::isfinite(about) || !std::isfinite(by) || by <= 0.0)
    return false;
  for (const Key &key : keys)
    if (const auto *clip = clipOf(timeline.tracks(), key)) {
      const double before = about - (clip->start + key.time / scaleOf(*clip));
      if (before > kKeyEpsilon)
        by = std::min(by, std::max(1.0, (about - clip->start) / before));
    }
  return place(timeline, keys, 1.0 / by,
               [about, by](const Key &key, const PhTimelineClip &clip) {
                 const double from = (about - clip.start) * scaleOf(clip);
                 return from + (key.time - from) * by;
               });
}

bool stagger(PhTimeline &timeline, Keys &keys, double step, bool upwards) {
  if (!std::isfinite(step) || step < 0.0)
    return false;
  const auto &tracks = timeline.tracks();
  const bool ofOneTrack = std::ranges::all_of(
      keys, [&](const Key &key) { return key.track == keys[0].track; });
  // Where its property is among those of its track, as they first come.
  const auto rowOf = [&](const Key &key) {
    std::vector<std::string> paths;
    for (const auto &clip : tracks[static_cast<size_t>(key.track)].clips)
      for (const PhAnimationTrack &property : clip.animation.tracks())
        if (std::ranges::find(paths, property.path()) == paths.end())
          paths.push_back(property.path());
    return static_cast<int>(std::ranges::find(paths, key.path) - paths.begin());
  };
  const auto groupOf = [&](const Key &key) {
    return ofOneTrack ? rowOf(key) : key.track;
  };

  constexpr double kNone = std::numeric_limits<double>::infinity();
  struct Group {
    double first = kNone; // on the timeline
    double room = kNone;  // back to where its clip begins
    double by = 0.0;
  };
  std::map<int, Group> groups; // from the top
  double first = kNone;
  for (const Key &key : keys)
    if (const auto *clip = clipOf(tracks, key)) {
      const double since = key.time / scaleOf(*clip);
      Group &group = groups[groupOf(key)];
      group.first = std::min(group.first, clip->start + since);
      group.room = std::min(group.room, since);
      first = std::min(first, clip->start + since);
    }
  size_t turn = 0;
  for (auto &[row, group] : groups) {
    const size_t nth = upwards ? groups.size() - 1 - turn : turn;
    group.by = std::max(first + static_cast<double>(nth) * step - group.first,
                        -group.room);
    ++turn;
  }
  return place(timeline, keys, 1.0,
               [&](const Key &key, const PhTimelineClip &clip) {
                 return key.time + groups[groupOf(key)].by * scaleOf(clip);
               });
}

bool remove(PhTimeline &timeline, const Keys &keys) {
  auto tracks = timeline.tracks();
  std::vector<OfProperty> properties = byProperty(keys);
  // A motion that was put there goes, and leaves what it is upon.
  std::erase_if(properties, [&](const OfProperty &each) {
    PhTimelineClip *clip = clipOf(tracks, each.first);
    PhAnimationTrack *property =
        clip ? clip->animation.findTrack(each.first.path) : nullptr;
    return !property || !PhMotionPresets::takeOffAll(*property, each.times);
  });
  Keys others;
  for (const Key &key : keys)
    if (findOf(properties, key) == properties.end())
      others.push_back(key);
  const auto before = tracks;
  if (!take(tracks, others, [](const Key &, size_t, const PhKeyframe &) {}) &&
      properties.empty())
    return false;
  for (const OfProperty &each : byProperty(others)) {
    const auto propertyIn = [&](auto &in) {
      auto *clip = clipOf(in, each.first);
      return clip ? clip->animation.findTrack(each.first.path) : nullptr;
    };
    const PhAnimationTrack *was = propertyIn(before);
    PhAnimationTrack *property = propertyIn(tracks);
    if (!was || !property)
      continue;
    PhMotionPresets::follow(
        *property, *was, [&](size_t, double time) -> std::optional<double> {
          if (std::ranges::any_of(each.times, [&](double other) {
                return std::abs(other - time) < kKeyEpsilon;
              }))
            return std::nullopt;
          return time;
        });
  }
  timeline.setTracks(std::move(tracks));
  return true;
}

bool setInterp(PhTimeline &timeline, const Keys &keys, PhKeyInterp interp,
               const std::optional<PhKeyEase> &ease) {
  bool any = false;
  for (const Key &key : keys)
    any |= PhTimelineEdits::setKeyInterp(timeline, key.track, key.clip,
                                         key.path, key.time, interp, ease);
  return any;
}

double beginOf(const PhTimeline &timeline, const Keys &keys) {
  auto tracks = timeline.tracks();
  double first = std::numeric_limits<double>::infinity();
  for (const Key &key : keys)
    if (const PhTimelineClip *clip = clipOf(tracks, key))
      first = std::min(first, clip->start + key.time / scaleOf(*clip));
  return std::isfinite(first) ? first : 0.0;
}

PhTimeline copy(const PhTimeline &timeline, const Keys &keys) {
  auto tracks = timeline.tracks();
  struct Copied {
    Key key;
    size_t channel;
    PhKeyframe frame; // of the timeline's time
    // A motion by itself instead of a key, by the time of its clip.
    std::optional<PhAnimationTrack> motion = {};
  };
  std::vector<Copied> all;
  double first = std::numeric_limits<double>::infinity();
  Keys others;
  for (const OfProperty &each : byProperty(keys)) {
    const PhTimelineClip *clip = clipOf(tracks, each.first);
    const PhAnimationTrack *property =
        clip ? clip->animation.findTrack(each.first.path) : nullptr;
    auto motion =
        property ? PhMotionPresets::alone(*property, each.times, scaleOf(*clip))
                 : std::nullopt;
    if (!motion) {
      for (const double time : each.times) {
        others.push_back(each.first);
        others.back().time = time;
      }
      continue;
    }
    for (const PhAnimationChannel &channel : motion->channels())
      first =
          std::min(first, clip->start + channel.startTime() / scaleOf(*clip));
    all.push_back({each.first, 0, {}, std::move(motion)});
  }
  take(tracks, others,
       [&](const Key &key, size_t channel, const PhKeyframe &frame) {
         const PhTimelineClip &clip = *clipOf(tracks, key);
         PhKeyframe own = atRate(frame, scaleOf(clip));
         own.time = clip.start + frame.time / scaleOf(clip);
         first = std::min(first, own.time);
         all.push_back({key, channel, own});
       });
  // By track, and as they were picked in each.
  std::ranges::stable_sort(all, {},
                           [](const Copied &each) { return each.key.track; });

  PhTimeline copied;
  std::map<int, size_t> places; // where each track is among the copied
  int from = -1;
  PhTimelineTrack *to = nullptr;
  for (auto &[key, channel, frame, motion] : all) {
    if (key.track != from) {
      from = key.track;
      const PhTimelineTrack &track = tracks[static_cast<size_t>(from)];
      to = &copied.addTrack(PhTimelineTrackKind::Animation, track.name);
      to->target = track.target;
      to->clips.emplace_back();
      places[from] = copied.tracks().size() - 1;
    }
    // Taken out, they left their property its type and its channels.
    const PhAnimationTrack &like =
        *clipOf(tracks, key)->animation.findTrack(key.path);
    PhAnimationTrack &property =
        to->clips[0].animation.track(key.path, like.typeName());
    if (property.typeName() != like.typeName())
      continue;
    property.ensureChannels(like.channels().size());
    if (motion) {
      const PhTimelineClip &clip = *clipOf(tracks, key);
      const double scale = scaleOf(clip);
      const auto where = [&](double time) {
        return clip.start + time / scale - first;
      };
      for (size_t c = 0; c < motion->channels().size(); ++c)
        for (const PhKeyframe &each : motion->channels()[c].keys()) {
          PhKeyframe own = atRate(each, scale);
          own.time = where(each.time);
          property.channel(c).insertKey(own);
        }
      property.setReplaced(PhReplaced::carried(
          *motion, property, 0.0, motion->endTime(), scale, where));
      continue;
    }
    frame.time -= first;
    property.channel(channel).insertKey(frame);
  }
  // What flows does so where it is put.
  for (const OfProperty &each : byProperty(others)) {
    const PhTimelineClip &clip = *clipOf(timeline.tracks(), each.first);
    const PhAnimationTrack *property =
        clip.animation.findTrack(each.first.path);
    const auto flow = property ? PhFlowingKeys::of(*property) : std::nullopt;
    if (!flow || !std::ranges::all_of(
                     std::array{flow->begin, flow->end}, [&](double time) {
                       return std::ranges::any_of(each.times, [&](double own) {
                         return std::abs(own - time) < kKeyEpsilon;
                       });
                     }))
      continue;
    const auto where = [&](double time) {
      return clip.start + time / scaleOf(clip) - first;
    };
    PhFlowingKeys::note(*copied.track(places[each.first.track])
                             .clips[0]
                             .animation.findTrack(each.first.path),
                        where(flow->begin), where(flow->end), flow->round);
  }
  return copied;
}

Keys paste(PhTimeline &timeline, const PhTimeline &copied, double time,
           const TrackFor &trackFor, const SubjectOf &subjectOf) {
  Keys pasted;
  time = std::max(time, 0.0);
  for (PhTimelineTrack from : copied.tracks()) {
    if (from.clips.empty())
      continue;
    const int index = trackFor(timeline, from);
    if (index < 0 || index >= static_cast<int>(timeline.tracks().size()))
      continue;
    double first = std::numeric_limits<double>::infinity(), last = 0.0;
    for (const PhAnimationTrack &property : from.clips[0].animation.tracks())
      for (const PhAnimationChannel &channel : property.channels())
        if (!channel.empty()) {
          first = std::min(first, channel.startTime());
          last = std::max(last, channel.endTime());
        }
    if (!std::isfinite(first))
      continue;

    const size_t before = pasted.size();
    auto tracks = timeline.tracks();
    PhTimelineTrack &to = tracks[static_cast<size_t>(index)];
    if (to.kind != PhTimelineTrackKind::Animation)
      continue;
    // They stay in one clip, that of the first.
    PhTimelineClip &clip = to.clipToKeyAt(time + first);
    clip.reachTo(clip.localTime(time + last));
    const double scale = scaleOf(clip);
    const PhFrameRate frameRate = timeline.frameRate();
    const int clipIndex = static_cast<int>(&clip - to.clips.data());
    for (const PhAnimationTrack &property : from.clips[0].animation.tracks()) {
      PhAnimationTrack &own =
          clip.animation.track(property.path(), property.typeName());
      if (own.typeName() != property.typeName())
        continue;
      const auto where = [&](double copiedTime) {
        return std::max(0.0, (time + copiedTime - clip.start) * scale);
      };
      // A motion that was copied by itself is upon what there is.
      if (!property.replaced().empty())
        if (const auto placed = PhMotionPresets::putAlone(
                own, property,
                subjectOf ? subjectOf(to.target) : PhMotionPresets::Subject{},
                scale, 0.5 * scale / phFrameRateToFps(frameRate, 60.0f),
                where)) {
          for (const double at : *placed)
            pasted.push_back({index, clipIndex, property.path(), at});
          continue;
        }
      own.ensureChannels(property.channels().size());
      std::vector<double> times;
      for (size_t c = 0; c < property.channels().size(); ++c)
        for (const PhKeyframe &frame : property.channels()[c].keys()) {
          PhKeyframe key = atRate(frame, 1.0 / scale);
          key.time = where(frame.time);
          own.channel(c).insertKey(key);
          if (std::ranges::none_of(times, [&](double each) {
                return std::abs(each - key.time) < kKeyEpsilon;
              }))
            times.push_back(key.time);
        }
      for (const double at : times)
        pasted.push_back({index, clipIndex, property.path(), at});
      if (const auto flow = PhFlowingKeys::of(property))
        PhFlowingKeys::note(own, where(flow->begin), where(flow->end),
                            flow->round);
    }
    if (pasted.size() > before)
      timeline.setTracks(std::move(tracks));
  }
  PhFlowingKeys::fit(timeline, &pasted);
  return pasted;
}

std::string toText(const PhTimeline &copied) {
  if (copied.tracks().empty())
    return {};
  PhTimeline value = copied;
  PhArchive doc = PhArchive::object();
  doc[kKeysKey] =
      PhReflectionArchive::save(&value, PhTypeRegistry::getType<PhTimeline>());
  return doc.dump(PhArchive::Format::TOML);
}

std::optional<PhTimeline> fromText(std::string_view text) {
  // Whatever else is on the clipboard, a book maybe, is not read through.
  if (text.find(kKeysKey) == std::string_view::npos)
    return std::nullopt;
  bool ok = false;
  const PhArchive doc =
      PhArchive::parse(std::string(text), PhArchive::Format::TOML, &ok);
  const PhArchive *keys = ok && doc.isObject() ? doc.find(kKeysKey) : nullptr;
  PhTimeline copied;
  if (!keys || !keys->isObject() ||
      !PhReflectionArchive::load(&copied, PhTypeRegistry::getType<PhTimeline>(),
                                 *keys) ||
      copied.tracks().empty())
    return std::nullopt;
  return copied;
}

} // namespace PhKeyEdits
