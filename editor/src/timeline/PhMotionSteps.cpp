#include "timeline/PhMotionSteps.hpp"

#include "timeline/PhKeyCuts.hpp"
#include "timeline/PhTimelineOwner.hpp"
#include <animation/PhAnimationValueAdapter.hpp>
#include <animation/PhTimeline.hpp>
#include <command/PhCommandGroup.hpp>
#include <command/component/PhAddComponentCommand.hpp>
#include <command/property/PhSetPropertyCommand.hpp>
#include <core/PhLog.hpp>
#include <core/PhNode.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <scene/PhSceneNode.hpp>

#include <QString>
#include <algorithm>
#include <ranges>
#include <utility>

namespace PhMotionSteps {

namespace {

using PhMotionPresets::Kind;

// Has its keys already: Auto Key is to see no edits in it.
class PhPutMotion final : public PhCommandGroup {
public:
  using PhCommandGroup::PhCommandGroup;
  void forEachEdit(const EditVisitor &) const override {}
};

constexpr double kKeyEpsilon = 1e-6;
// What is too short to be seen.
constexpr double kInstant = 1e-3;

// ── What is keyed ────────────────────────────────────────────────────────────

// Eased keys one after the other.
struct Run {
  int clip;
  double from, to; // on the timeline
};

double onTimeline(const PhTimelineClip &clip, double local) {
  const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
  return clip.start + (local - clip.from) / scale;
}

const std::vector<PhKeyframe> *keysIn(const PhTimelineClip &clip,
                                      const std::string &path) {
  const PhAnimationTrack *property = clip.animation.findTrack(path);
  return property && !property->channels().empty()
             ? &property->channels()[0].keys()
             : nullptr;
}

std::vector<Run> runsOf(const PhTimeline &timeline, int track,
                        const std::string &path) {
  std::vector<Run> runs;
  if (track < 0 || track >= std::ssize(timeline.tracks()))
    return runs;
  const auto &clips = timeline.tracks()[static_cast<size_t>(track)].clips;
  for (size_t c = 0; c < clips.size(); ++c) {
    const std::vector<PhKeyframe> *keys = keysIn(clips[c], path);
    for (size_t i = 0; keys && i < keys->size(); ++i) {
      const size_t first = i;
      while (i + 1 < keys->size() &&
             ((*keys)[i].interp == PhKeyInterp::Eased ||
              (*keys)[i].interp == PhKeyInterp::Handles))
        ++i;
      if (i > first)
        runs.push_back({static_cast<int>(c),
                        onTimeline(clips[c], (*keys)[first].time),
                        onTimeline(clips[c], (*keys)[i].time)});
    }
  }
  return runs;
}

// The track with what is keyed of it, or -1.
int lookFor(const PhTimeline &timeline, PhObject *owner, PhObject &object,
            const std::string &path) {
  int track = -1;
  if (PhTimelineOwner::isTimeline(owner)) {
    track = PhTimelineOwner::trackOf(timeline, object, path);
  } else {
    // Looking for it makes one where there is none.
    PhTimeline looked = timeline;
    track = PhTimelineOwner::trackFor(looked, owner, object, path);
  }
  return track < std::ssize(timeline.tracks()) ? track : -1;
}

bool isUnderWay(const PhTimeline &timeline, int track, const std::string &path,
                double time) {
  return std::ranges::any_of(runsOf(timeline, track, path), [&](const Run &r) {
    return time > r.from - kKeyEpsilon && time < r.to - kKeyEpsilon;
  });
}

} // namespace

std::unique_ptr<PhCommand> stepOf(const std::string &name,
                                  std::vector<std::unique_ptr<PhCommand>> added,
                                  std::vector<PhScenePropertyEdit> edits) {
  std::erase_if(edits, [](const PhScenePropertyEdit &edit) {
    const auto *node = dynamic_cast<PhNode *>(edit.target.get());
    return node && node->isPropertyLocked(edit.name);
  });
  // Each knows what it changes from while all is as it is now.
  std::vector<std::unique_ptr<PhCommand>> sets;
  for (PhScenePropertyEdit &edit : edits)
    sets.push_back(std::make_unique<PhSetPropertyCommand>(
        edit.target.get(), std::move(edit.name), std::move(edit.value)));
  for (const auto &add : std::views::reverse(added))
    add->undo();
  if (sets.empty())
    return nullptr;
  auto made = std::make_unique<PhPutMotion>(name);
  for (auto &add : added)
    made->add(std::move(add));
  for (auto &set : sets)
    made->add(std::move(set));
  return made;
}

std::optional<PhVariant> valueAt(const PhTimeline &timeline, int track,
                                 const std::string &path, double time) {
  const auto index = static_cast<size_t>(track);
  for (auto &sample : timeline.sampleTrack(index, time))
    if (sample.path == path)
      return std::move(sample.value);
  for (auto &ended : timeline.sampleEnded(index, -1.0, time))
    if (ended.path == path)
      return std::move(ended.value);
  return std::nullopt;
}

PhVariant valueOf(const PhTimeline &timeline, PhObject *owner, PhObject &object,
                  const std::string &path, double time) {
  const int track = lookFor(timeline, owner, object, path);
  if (track >= 0)
    if (auto value = valueAt(timeline, track, path, time))
      return std::move(*value);
  return object.getProperty(path);
}

bool isKeyed(const PhTimeline &timeline, PhObject *owner, PhObject &object,
             const std::string &path) {
  const int track = lookFor(timeline, owner, object, path);
  return track >= 0 && timeline.tracks()[static_cast<size_t>(track)].keys(path);
}

std::vector<std::vector<double>> valuesOf(const PhTimeline &timeline,
                                          PhObject *owner, PhObject &object,
                                          const std::string &path) {
  std::vector<std::vector<double>> all;
  const int track = lookFor(timeline, owner, object, path);
  if (track < 0)
    return all;
  for (const PhTimelineClip &clip :
       timeline.tracks()[static_cast<size_t>(track)].clips) {
    const PhAnimationTrack *property = clip.animation.findTrack(path);
    if (!property || property->channels().empty())
      continue;
    const PhAnimationValueAdapter *known =
        PhAnimationAdapterRegistry::find(property->typeName());
    for (const PhKeyframe &key : property->channels()[0].keys())
      all.push_back(
          (known ? *known : *PhAnimationAdapterRegistry::scalarFallback())
              .numbersOf(property->sample(key.time)));
  }
  return all;
}

bool put(PhTimeline &timeline, PhObject *owner, PhObject &object,
         const Change &change, double time, PhKeyEdits::Keys &placed) {
  const std::string &path = change.path;
  const int track = PhTimelineOwner::trackFor(timeline, owner, object, path);
  if (track < 0)
    return false;
  PhTimelineTrack &lane = timeline.track(static_cast<size_t>(track));
  PhTimelineClip &clip = lane.clipToKeyAt(time);
  const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
  const double begin = std::max(0.0, clip.localTime(time));
  const double end = begin + change.seconds * scale;
  clip.reachTo(end);
  PhAnimationTrack &property = clip.animation.track(path, change.typeName);
  if (property.typeName() != change.typeName)
    return false;
  const PhAnimationValueAdapter *known =
      PhAnimationAdapterRegistry::find(change.typeName);
  const PhAnimationValueAdapter &adapter =
      known ? *known : *PhAnimationAdapterRegistry::scalarFallback();
  auto first = adapter.keysOf(change.from, begin, PhKeyInterp::Eased);
  auto last = adapter.keysOf(change.to, end, PhKeyInterp::Auto);
  property.ensureChannels(first.size());
  const std::vector<PhAnimationChannel> was = property.channels();
  for (size_t c = 0; c < first.size(); ++c) {
    PhAnimationChannel &channel = property.channel(c);
    std::vector<PhKeyframe> keys = channel.keys();
    const auto leadsOn = [](const PhKeyframe &key) {
      return key.interp == PhKeyInterp::Eased ||
             key.interp == PhKeyInterp::Handles;
    };
    auto cut = PhKeyCuts::before(was[c], begin, [&](double at) {
      return adapter.keysOf(adapter.numbersOf(adapter.sample(was, at)), at,
                            PhKeyInterp::Handles)[c];
    });
    double until = end;
    for (size_t i = 1; i < keys.size(); ++i)
      if (leadsOn(keys[i - 1]) && keys[i - 1].time < begin - kKeyEpsilon &&
          keys[i].time > begin + kKeyEpsilon)
        until = std::max(until, keys[i].time);
    std::erase_if(keys, [&](const PhKeyframe &key) {
      return key.time < until + kKeyEpsilon;
    });
    keys.insert(keys.begin(), std::make_move_iterator(cut.keys.begin()),
                std::make_move_iterator(cut.keys.end()));
    channel.setKeys(std::move(keys));
    first[c].inTangent = cut.inTangent;
    first[c].ease.easing = change.easing;
    channel.insertKey(first[c]);
    channel.insertKey(last[c]);
  }
  const auto index = static_cast<int>(&clip - lane.clips.data());
  placed.push_back({track, index, path, begin});
  placed.push_back({track, index, path, end});
  return true;
}

void nameTrack(PhTimeline &timeline, int track, PhObject &component,
               const std::string &motion, std::span<const char *const> names) {
  auto tracks = timeline.tracks();
  std::string &name = tracks[static_cast<size_t>(track)].name;
  const std::string start =
      PhTimelineOwner::displayName(&component).toStdString() + " › ";
  if (name != PhTimelineOwner::targetName(&component).toStdString() &&
      std::ranges::none_of(
          names, [&](const char *each) { return name == start + each; }))
    return;
  name = start + motion;
  timeline.setTracks(std::move(tracks));
}

void join(PhTimeline &timeline, std::span<const Mover> movers) {
  static const std::string kPath = "progress";
  struct Turn : Run {
    Mover mover;
  };
  std::vector<Turn> turns;
  for (const Mover &mover : movers)
    for (const Run &run : runsOf(timeline, mover.track, kPath))
      turns.push_back({run, mover});
  // Of two that begin at once neither is before the other.
  std::ranges::stable_sort(turns, [](const Turn &a, const Turn &b) {
    return a.from < b.from - kKeyEpsilon;
  });

  auto tracks = timeline.tracks();
  const auto clipOf = [&](const Turn &turn) -> PhTimelineClip & {
    return tracks[static_cast<size_t>(turn.mover.track)]
        .clips[static_cast<size_t>(turn.clip)];
  };
  const auto change = [&](const Turn &turn, auto &&edit) {
    PhTimelineClip &clip = clipOf(turn);
    PhAnimationChannel &channel =
        clip.animation.track(kPath, "float").channel(0);
    std::vector<PhKeyframe> keys = channel.keys();
    edit(clip, keys);
    channel.setKeys({});
    for (const PhKeyframe &key : keys)
      channel.insertKey(key);
    if (!keys.empty())
      clip.reachTo(channel.keys().back().time);
  };
  // Those that hold a value beside the ones that move, from `after` to `before`
  // of the clip: put there by an earlier join.
  const auto dropHeld = [](std::vector<PhKeyframe> &keys, double after,
                           double before) {
    std::erase_if(keys, [&](const PhKeyframe &key) {
      return key.interp == PhKeyInterp::Constant &&
             key.time > after + kKeyEpsilon && key.time < before - kKeyEpsilon;
    });
  };
  // Of the same mover, in the same clip.
  const auto isBeside = [](const Turn &a, const Turn &b) {
    return a.mover.track == b.mover.track && a.clip == b.clip;
  };

  for (size_t i = 1; i < turns.size(); ++i) {
    const Turn &next = turns[i];
    // The last one that began before it.
    size_t p = i;
    while (p > 0 && turns[p - 1].from > next.from - kKeyEpsilon)
      --p;
    if (next.mover.isLeaving || p == 0)
      continue;
    const Turn &before = turns[p - 1];
    const bool isBack = before.mover.isLeaving;
    // Once the one that goes out is done the other one hides it, so that
    // either can be moved a little without it showing between them.
    const bool isApart = next.from > before.to + 2.0 * kInstant;
    const double swap = isApart ? (before.to + next.from) / 2.0 : next.from;

    change(next, [&](PhTimelineClip &clip, std::vector<PhKeyframe> &keys) {
      double since = clip.from - 1.0;
      for (size_t j = 0; j < i; ++j)
        if (isBeside(turns[j], next))
          since = clip.localTime(turns[j].to);
      const double begins = clip.localTime(next.from);
      dropHeld(keys, since, begins);
      if (since < clip.from && begins > clip.from + kKeyEpsilon)
        keys.push_back({clip.from, 1.0, PhKeyInterp::Constant});
      if (isBack && isApart)
        keys.push_back({clip.localTime(swap), 0.0, PhKeyInterp::Constant});
    });
    if (!isBack)
      continue;
    change(before, [&](PhTimelineClip &clip, std::vector<PhKeyframe> &keys) {
      const double at = clip.localTime(swap);
      const double ends = clip.localTime(before.to);
      double until = 1e30;
      for (size_t j = turns.size(); j-- > p;)
        if (isBeside(turns[j], before))
          until = clip.localTime(turns[j].from);
      dropHeld(keys, ends, until);
      // It gets no further than to where the other one begins.
      if (at < ends - kKeyEpsilon) {
        const PhAnimationChannel was =
            clip.animation.findTrack(kPath)->channels()[0];
        const auto cut = PhKeyCuts::before(was, at, [&](double time) {
          return PhKeyframe(time, was.evaluate(time), PhKeyInterp::Handles);
        });
        std::erase_if(keys, [&](const PhKeyframe &key) {
          return key.time < ends + kKeyEpsilon;
        });
        keys.insert(keys.begin(), cut.keys.begin(), cut.keys.end());
        keys.push_back({at, was.evaluate(at), PhKeyInterp::Constant});
        keys.back().inTangent = cut.inTangent;
      }
      const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
      keys.push_back({isApart ? at : std::min(at, ends) + kInstant * scale, 0.0,
                      PhKeyInterp::Constant});
    });
  }
  timeline.setTracks(std::move(tracks));
}

// ── The step ─────────────────────────────────────────────────────────────────

bool Making::add(PhSceneNode &node,
                 const std::shared_ptr<PhComponent> &component, size_t index) {
  auto add = std::make_unique<PhAddComponentCommand>(&node, component, index);
  add->execute();
  if (component->ownerNode() != &node)
    return false;
  added.push_back(std::move(add));
  return true;
}
void Making::set(PhObject &object, const std::string &path, PhVariant value) {
  auto set =
      std::make_unique<PhSetPropertyCommand>(&object, path, std::move(value));
  set->execute();
  added.push_back(std::move(set));
}
int Making::add(PhTimeline &timeline, PhObject *owner, PhSceneNode &node,
                const std::shared_ptr<PhComponent> &component,
                const std::string &path, size_t index) {
  if (!add(node, component, index))
    return -1;
  const PhTimeline without = timeline;
  const int track =
      PhTimelineOwner::trackFor(timeline, owner, *component, path);
  if (track < 0) {
    timeline = without;
    added.back()->undo();
    added.pop_back();
  }
  return track;
}

std::unique_ptr<PhCommand>
Making::step(const std::string &name, std::vector<PhScenePropertyEdit> edits) {
  if (!edits.empty())
    edits.insert(edits.end(), std::make_move_iterator(settings.begin()),
                 std::make_move_iterator(settings.end()));
  return PhMotionSteps::stepOf(name, std::move(added), std::move(edits));
}

PhKeyEdits::Keys fill(PhTimeline &timeline, const PhKeyEdits::Keys &ends,
                      const std::string &path, double seconds,
                      const std::vector<PhAnimationTrack> &all) {
  PhKeyEdits::Keys filled = ends;
  auto tracks = timeline.tracks();
  PhTimelineClip &clip = tracks[static_cast<size_t>(ends.front().track)]
                             .clips[static_cast<size_t>(ends.front().clip)];
  const double begin = ends.front().time, end = ends.back().time;
  const double scale = (end - begin) / seconds;
  const auto isIn = [&](const PhKeyframe &key) {
    return key.time > begin - kKeyEpsilon && key.time < end + kKeyEpsilon;
  };
  for (const PhAnimationTrack &property : all) {
    const bool isPath = property.path() == path;
    PhAnimationTrack &own =
        clip.animation.track(property.path(), property.typeName());
    if (own.typeName() != property.typeName())
      continue;
    own.ensureChannels(property.channels().size());
    std::vector<double> times;
    for (size_t c = 0; c < property.channels().size(); ++c) {
      std::vector<PhKeyframe> keys = own.channels()[c].keys();
      // Until what comes next it stays as that has it.
      const auto last = std::ranges::find_if(keys, [&](const PhKeyframe &key) {
        return isPath && std::abs(key.time - end) < kKeyEpsilon;
      });
      const PhKeyInterp leadsOn =
          last != keys.end() ? last->interp : PhKeyInterp::Auto;
      std::erase_if(keys, isIn);
      PhAnimationChannel &channel = own.channel(c);
      channel.setKeys(std::move(keys));
      for (PhKeyframe key : property.channels()[c].keys()) {
        key.time = std::max(0.0, begin + key.time * scale);
        key.inTangent /= scale;
        key.outTangent /= scale;
        if (isPath && std::abs(key.time - end) < kKeyEpsilon)
          key.interp = leadsOn;
        channel.insertKey(key);
        if (std::ranges::none_of(times, [&](double each) {
              return std::abs(each - key.time) < kKeyEpsilon;
            }))
          times.push_back(key.time);
      }
    }
    for (const double at : times) {
      clip.reachTo(at);
      if (std::ranges::none_of(filled, [&](const PhKeyEdits::Key &key) {
            return key.path == property.path() &&
                   std::abs(key.time - at) < kKeyEpsilon;
          }))
        filled.push_back(
            {ends.front().track, ends.front().clip, property.path(), at});
    }
  }
  timeline.setTracks(std::move(tracks));
  return filled;
}

namespace {

// What the one a motion is instead of had keyed beside its path goes with it.
void clearBeside(PhTimeline &timeline, const PhKeyEdits::Keys &ends,
                 const std::string &path) {
  auto tracks = timeline.tracks();
  PhAnimationClip &animation =
      tracks[static_cast<size_t>(ends.front().track)]
          .clips[static_cast<size_t>(ends.front().clip)]
          .animation;
  auto properties = animation.tracks();
  std::erase_if(properties, [&](PhAnimationTrack &property) {
    if (property.path() == path)
      return false;
    for (size_t c = 0; c < property.channels().size(); ++c) {
      std::vector<PhKeyframe> keys = property.channels()[c].keys();
      std::erase_if(keys, [&](const PhKeyframe &key) {
        return key.time > ends.front().time - kKeyEpsilon &&
               key.time < ends.back().time + kKeyEpsilon;
      });
      property.channel(c).setKeys(std::move(keys));
    }
    return property.empty();
  });
  animation.setTracks(std::move(properties));
  timeline.setTracks(std::move(tracks));
}

} // namespace

PhComponent *Making::put(PhScene &scene, PhObject *owner, PhTimeline &timeline,
                         PhSceneNode &node, const Moving &moving, double time,
                         PhKeyEdits::Keys &placed) {
  const double begin = time + moving.after;
  const auto isBeside = [&](PhComponent *each) {
    return std::ranges::find(moving.beside, each) != moving.beside.end();
  };
  const bool isTimeline = PhTimelineOwner::isTimeline(owner);
  // Where that is only shown over what the scene is, that is to be the thing as
  // it is without the motion.
  const bool isOnlyShown = PhTimelineOwner::canPreview(owner);
  PhComponent *mover = nullptr;
  for (PhComponent *each : node.nodeComponents()) {
    if (moving.isOnlyOne && moving.keyed(*each)) {
      if (each->isLockedInHierarchy() ||
          !PhTimelineOwner::reaches(scene, owner, *each))
        return nullptr;
      mover = each;
      break;
    }
    const auto keyed = moving.keyed(*each);
    if (!keyed || keyed->kind != moving.kind || isBeside(each) ||
        each->isLockedInHierarchy() ||
        !PhTimelineOwner::reaches(scene, owner, *each))
      continue;
    PhTimeline looked = timeline;
    const int track =
        PhTimelineOwner::trackFor(looked, owner, *each, moving.path);
    if (isUnderWay(looked, track, moving.path, begin))
      mover = each;
  }
  const bool isNew = !mover;
  if (isNew) {
    mover = moving.component.get();
    if (add(timeline, owner, node, moving.component, moving.path) < 0) {
      PH_LOG_WARN("{}: an animation clip reaches only the first {} of a layer "
                  "that is under its own. Use a Timeline to put more than one "
                  "of these motions on it",
                  node.name(),
                  PhTimelineOwner::componentName(*mover).toStdString());
      return nullptr;
    }
  }

  PhMotionPresets::Subject subject;
  subject.progress = {moving.path, "float", {moving.from}};
  const PhMotionPresets::Preset preset{
      "",
      moving.name.c_str(),
      moving.kind,
      moving.seconds,
      {{PhMotionPresets::Of::Progress,
        {{0.0, moving.from, moving.easing}, {1.0, moving.to}}}}};
  const int track =
      PhTimelineOwner::trackFor(timeline, owner, *mover, moving.path);
  auto keys = PhMotionPresets::put(timeline, track, begin, preset, subject);
  if (!moving.keys.empty() && keys.size() > 1) {
    clearBeside(timeline, keys, moving.path);
    keys = fill(timeline, keys, moving.path, moving.seconds, moving.keys);
  }
  // In a clip that says what it animates.
  if (isTimeline)
    nameTrack(timeline, track, *mover,
              moving.name.empty()
                  ? PhTimelineOwner::componentName(*mover).toStdString()
                  : moving.name,
              moving.names);
  placed.insert(placed.end(), keys.begin(), keys.end());

  // The way it is to be set up; how far it is comes after.
  if (!isNew)
    for (const PhPropertyInfo &each : mover->typeInfo()->properties())
      if (each.name() != moving.path && !each.isReadOnly() &&
          std::ranges::find(moving.kept, each.name()) == moving.kept.end())
        settings.push_back({PhRef<PhObject>(mover), each.name(),
                            moving.component->getProperty(each.name())});
  if (!isNew && !mover->isEnabled())
    settings.push_back({PhRef<PhObject>(mover), "enabled", PhVariant(true)});

  struct Beside {
    PhComponent *component;
    std::string path;
    int track;
  };
  std::vector<Beside> movers;
  if (moving.kind == Kind::Emphasis || moving.isOnlyOne) {
    movers.push_back({mover, moving.path, track});
  } else if (isTimeline) {
    std::vector<Mover> all;
    for (PhComponent *each : node.nodeComponents()) {
      const auto keyed = moving.keyed(*each);
      if (!keyed || keyed->kind == Kind::Emphasis ||
          (keyed->kind == moving.kind && isBeside(each)))
        continue;
      const int its = PhTimelineOwner::trackOf(timeline, *each, keyed->path);
      if (its < 0)
        continue;
      movers.push_back({each, keyed->path, its});
      all.push_back({its, keyed->kind == Kind::Out});
    }
    join(timeline, all);
  }

  const auto show = [&](PhComponent *each, const std::string &path,
                        PhVariant value) {
    if (isNew && each == mover)
      each->setProperty(path, value);
    else
      settings.push_back({PhRef<PhObject>(each), path, std::move(value)});
  };
  if (isOnlyShown) {
    const double rest = moving.kind == Kind::In ? moving.to : moving.from;
    show(mover, moving.path, PhVariant(static_cast<float>(rest)));
    return mover;
  }
  for (const Beside &each : movers)
    if (auto value = valueAt(timeline, each.track, each.path, time))
      show(each.component, each.path, std::move(*value));
  return mover;
}

} // namespace PhMotionSteps
