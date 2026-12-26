#include "timeline/PhTextMotions.hpp"

#include "timeline/PhTimelineOwner.hpp"
#include <animation/PhTimeline.hpp>
#include <command/PhCommandGroup.hpp>
#include <command/component/PhAddComponentCommand.hpp>
#include <command/property/PhSetPropertyCommand.hpp>
#include <core/PhLog.hpp>
#include <core/PhNode.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneNode.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>

#include <QString>
#include <QTextBoundaryFinder>
#include <algorithm>
#include <cmath>
#include <optional>
#include <ranges>
#include <utility>

namespace PhTextMotions {

namespace {

using enum PhTweenEasing;
using Unit = Animator::Unit;
using Order = Animator::Order;

constexpr double kKeyEpsilon = 1e-6;
// What is too short to be seen.
constexpr double kInstant = 1e-3;
// A long text does not take longer than this, or than so much typed.
constexpr double kLongest = 2.5;
constexpr double kLongestTyped = 10.0;

const std::vector<Motion> &motions() {
  static const std::vector<Motion> all = {
      {.id = "fadeIn",
       .name = "Fade In",
       .kind = Kind::In,
       .each = 0.5,
       .after = 0.04,
       .easing = EaseOutQuad,
       .opacity = 0.0f},
      {.id = "randomIn",
       .name = "Fade In at Random",
       .kind = Kind::In,
       .each = 0.5,
       .after = 0.04,
       .easing = EaseOutQuad,
       .opacity = 0.0f,
       .order = Order::Random},
      {.id = "riseIn",
       .name = "Rise In",
       .kind = Kind::In,
       .each = 0.5,
       .after = 0.04,
       .easing = EaseOutCubic,
       .position = {0.0f, -0.6f},
       .opacity = 0.0f},
      {.id = "fallIn",
       .name = "Fall In",
       .kind = Kind::In,
       .each = 0.5,
       .after = 0.04,
       .easing = EaseOutCubic,
       .position = {0.0f, 0.6f},
       .opacity = 0.0f},
      {.id = "slideIn",
       .name = "Slide In",
       .kind = Kind::In,
       .each = 0.5,
       .after = 0.04,
       .easing = EaseOutCubic,
       .position = {1.0f, 0.0f},
       .opacity = 0.0f},
      {.id = "popIn",
       .name = "Pop In",
       .kind = Kind::In,
       .each = 0.5,
       .after = 0.05,
       .easing = EaseOutBack,
       .scale = 0.0f},
      {.id = "zoomIn",
       .name = "Zoom In",
       .kind = Kind::In,
       .each = 0.5,
       .after = 0.05,
       .easing = EaseOutCubic,
       .scale = 2.5f,
       .opacity = 0.0f},
      {.id = "spinIn",
       .name = "Spin In",
       .kind = Kind::In,
       .each = 0.6,
       .after = 0.05,
       .easing = EaseOutCubic,
       .rotation = 180.0f,
       .scale = 0.0f},
      {.id = "typeIn",
       .name = "Type",
       .kind = Kind::In,
       .each = 0.06,
       .after = 0.06,
       .easing = EaseOutExpo,
       .opacity = 0.0f,
       .types = true},
      {.id = "gatherIn",
       .name = "Gather",
       .kind = Kind::In,
       .each = 1.0,
       .after = 0.0,
       .easing = EaseOutCubic,
       .opacity = 0.0f,
       .spacing = 0.5f,
       .types = true},

      {.id = "fadeOut",
       .name = "Fade Out",
       .kind = Kind::Out,
       .each = 0.5,
       .after = 0.04,
       .easing = EaseInQuad,
       .opacity = 0.0f},
      {.id = "randomOut",
       .name = "Fade Out at Random",
       .kind = Kind::Out,
       .each = 0.5,
       .after = 0.04,
       .easing = EaseInQuad,
       .opacity = 0.0f,
       .order = Order::Random},
      {.id = "riseOut",
       .name = "Rise Out",
       .kind = Kind::Out,
       .each = 0.5,
       .after = 0.04,
       .easing = EaseInCubic,
       .position = {0.0f, 0.6f},
       .opacity = 0.0f},
      {.id = "fallOut",
       .name = "Fall Out",
       .kind = Kind::Out,
       .each = 0.5,
       .after = 0.04,
       .easing = EaseInCubic,
       .position = {0.0f, -0.6f},
       .opacity = 0.0f},
      {.id = "slideOut",
       .name = "Slide Out",
       .kind = Kind::Out,
       .each = 0.5,
       .after = 0.04,
       .easing = EaseInCubic,
       .position = {-1.0f, 0.0f},
       .opacity = 0.0f},
      {.id = "popOut",
       .name = "Pop Out",
       .kind = Kind::Out,
       .each = 0.4,
       .after = 0.05,
       .easing = EaseInBack,
       .scale = 0.0f},
      {.id = "zoomOut",
       .name = "Zoom Out",
       .kind = Kind::Out,
       .each = 0.5,
       .after = 0.05,
       .easing = EaseInCubic,
       .scale = 2.5f,
       .opacity = 0.0f},
      {.id = "spinOut",
       .name = "Spin Out",
       .kind = Kind::Out,
       .each = 0.6,
       .after = 0.05,
       .easing = EaseInCubic,
       .rotation = -180.0f,
       .scale = 0.0f},
      {.id = "typeOut",
       .name = "Delete",
       .kind = Kind::Out,
       .each = 0.04,
       .after = 0.04,
       .easing = EaseOutExpo,
       .opacity = 0.0f,
       .order = Order::Backward,
       .types = true},
      {.id = "scatterOut",
       .name = "Scatter",
       .kind = Kind::Out,
       .each = 1.0,
       .after = 0.0,
       .easing = EaseInCubic,
       .opacity = 0.0f,
       .spacing = 0.5f,
       .types = true},

      {.id = "wave",
       .name = "Wave",
       .kind = Kind::Emphasis,
       .each = 0.6,
       .after = 0.05,
       .easing = Linear,
       .position = {0.0f, 0.35f}},
      {.id = "pulse",
       .name = "Pulse",
       .kind = Kind::Emphasis,
       .each = 0.6,
       .after = 0.05,
       .easing = Linear,
       .scale = 1.35f},
      {.id = "tilt",
       .name = "Tilt",
       .kind = Kind::Emphasis,
       .each = 0.6,
       .after = 0.05,
       .easing = Linear,
       .rotation = 20.0f},
      {.id = "highlight",
       .name = "Highlight",
       .kind = Kind::Emphasis,
       .each = 0.6,
       .after = 0.05,
       .easing = Linear,
       .recolors = true},
  };
  return all;
}

Unit unitOf(const Motion &motion, Unit unit) {
  return motion.types && unit == Unit::Letters ? Unit::Characters : unit;
}

// How many times as long words and lines wait for the one before.
double pauseOf(Unit unit) {
  return unit == Unit::Words ? 2.5 : unit == Unit::Lines ? 4.0 : 1.0;
}

const char *pathOf(const Animator &animator) {
  return animator.selection() == Animator::Selection::Range ? "offset"
                                                            : "progress";
}
Kind kindOf(const Animator &animator) {
  return animator.selection() == Animator::Selection::Range ? Kind::Emphasis
         : animator.leaving()                               ? Kind::Out
                                                            : Kind::In;
}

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

// What the keys make of it, also after the last of them.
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

bool isUnderWay(const PhTimeline &timeline, int track, const std::string &path,
                double time) {
  return std::ranges::any_of(runsOf(timeline, track, path), [&](const Run &r) {
    return time > r.from - kKeyEpsilon && time < r.to - kKeyEpsilon;
  });
}

// ── The step ─────────────────────────────────────────────────────────────────

// Has its keys already: Auto Key is to see no edits in it.
class PhPutTextMotion final : public PhCommandGroup {
public:
  using PhCommandGroup::PhCommandGroup;
  void forEachEdit(const EditVisitor &) const override {}
};

// A text has a track for each of its motions, called what that is; one with a
// name somebody gave it keeps that.
void nameTrack(PhTimeline &timeline, int track, PhObject &animator,
               const Motion &motion) {
  auto tracks = timeline.tracks();
  std::string &name = tracks[static_cast<size_t>(track)].name;
  const std::string start =
      PhTimelineOwner::displayName(&animator).toStdString() + " › ";
  if (name != PhTimelineOwner::targetName(&animator).toStdString() &&
      std::ranges::none_of(motions(), [&](const Motion &each) {
        return name == start + each.name;
      }))
    return;
  name = start + motion.name;
  timeline.setTracks(std::move(tracks));
}

std::vector<Animator *> animatorsOf(PhSceneNode &node) {
  std::vector<Animator *> all;
  for (PhComponent *component : node.nodeComponents())
    if (auto *animator = dynamic_cast<Animator *>(component))
      all.push_back(animator);
  return all;
}

} // namespace

std::span<const Motion> all() { return motions(); }

const Motion *find(std::string_view id) {
  const auto it = std::ranges::find_if(
      motions(), [&](const Motion &motion) { return motion.id == id; });
  return it == motions().end() ? nullptr : &*it;
}

PhTextLayerComponent *textOf(PhObject &object) {
  auto *node = dynamic_cast<PhSceneNode *>(PhTimelineOwner::nodeOf(&object));
  if (node)
    for (PhComponent *component : node->nodeComponents())
      if (auto *text = dynamic_cast<PhTextLayerComponent *>(component))
        return text;
  return nullptr;
}

int countOf(const std::string &text, Unit unit) {
  const QString all = QString::fromStdString(text);
  int count = 0;
  if (unit == Unit::Lines) {
    for (const QString &line : all.split('\n'))
      count += line.isEmpty() ? 0 : 1;
  } else if (unit == Unit::Words) {
    const QString words = all.simplified();
    count = words.isEmpty() ? 0 : static_cast<int>(words.count(' ')) + 1;
  } else {
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, all);
    for (qsizetype from = 0, to; (to = finder.toNextBoundary()) >= 0; from = to)
      if (all[from] != '\n' &&
          (unit == Unit::Characters || !all[from].isSpace()))
        ++count;
  }
  return count;
}

bool takes(const PhTextLayerComponent &text, const Motion &motion, Unit unit) {
  if (unit != Unit::Letters)
    return !motion.types && countOf(text.text(), unit) > 1;
  return countOf(text.text(), unit) > 0;
}

Setup setupOf(const Motion &motion, Unit unit,
              const PhTextLayerComponent &text) {
  Setup setup;
  setup.animator = std::make_shared<Animator>();
  Animator &animator = *setup.animator;
  const auto size = static_cast<float>(text.fontSize());
  animator.setUnit(unitOf(motion, unit));
  animator.setOrder(motion.order);
  animator.setPosition(motion.position * size);
  animator.setRotation(motion.rotation);
  animator.setScale({motion.scale, motion.scale});
  animator.setOpacity(motion.opacity);
  animator.setLetterSpacing(motion.spacing * size);
  animator.setRecolors(motion.recolors);

  const int count = std::max(countOf(text.text(), animator.unit()), 1);
  const double after = motion.after * pauseOf(unit);
  const double longest =
      std::max(motion.each, motion.types ? kLongestTyped : kLongest);
  if (motion.kind == Kind::Emphasis) {
    // A part of the text goes along it. It is as wide as each takes to go
    // through it, and it goes from right before the text to right after it.
    setup.path = "offset";
    setup.seconds = std::min(count * after + motion.each, longest);
    const double width = motion.each / (setup.seconds - motion.each);
    animator.setSelection(Animator::Selection::Range);
    animator.setFalloff(Animator::Falloff::Smooth);
    animator.setStart(0.0f);
    animator.setEnd(static_cast<float>(width));
    setup.from = -width;
    animator.setOffset(static_cast<float>(setup.from));
    return setup;
  }
  setup.path = "progress";
  animator.setEasing(motion.easing);
  animator.setLeaving(motion.kind == Kind::Out);
  const double others = count - 1;
  setup.seconds = std::min(motion.each + others * after, longest);
  animator.setOverlap(
      others > 0.0 ? static_cast<float>(1.0 - (setup.seconds - motion.each) /
                                                  (others * motion.each))
                   : 1.0f);
  return setup;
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
    // Once the one that goes out is done the other one hides the text, so that
    // either can be moved a little without the text showing between them.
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
        const double there =
            clip.animation.findTrack(kPath)->channels()[0].evaluate(at);
        std::erase_if(keys, [&](const PhKeyframe &key) {
          return key.time > at - kKeyEpsilon && key.time < ends + kKeyEpsilon;
        });
        keys.push_back({at, there, PhKeyInterp::Constant});
      }
      const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
      keys.push_back({isApart ? at : std::min(at, ends) + kInstant * scale, 0.0,
                      PhKeyInterp::Constant});
    });
  }
  timeline.setTracks(std::move(tracks));
}

Placed placed(PhScene &scene, PhObject *owner,
              const std::vector<std::string> &objectIds, const Motion &motion,
              Unit unit, double time, const std::string &name) {
  Placed result;
  if (!owner)
    return result;
  const bool isTimeline = PhTimelineOwner::isTimeline(owner);
  // Where that is only shown over what the scene is, that is to be the text as
  // it is without the motion.
  const bool isOnlyShown = PhTimelineOwner::canPreview(owner);
  // On their layers while the keys are made, as a clip names its targets by
  // where they are.
  std::vector<std::unique_ptr<PhCommand>> added;
  std::vector<PhScenePropertyEdit> settings;

  const auto put = [&](PhTimeline &timeline, PhTextLayerComponent &text) {
    PhSceneNode *node = text.ownerNode();
    if (!node || node->isLockedInHierarchy() || !takes(text, motion, unit))
      return;
    const Setup setup = setupOf(motion, unit, text);

    Animator *animator = nullptr;
    for (Animator *each : animatorsOf(*node)) {
      if (kindOf(*each) != motion.kind || each->isLockedInHierarchy() ||
          !PhTimelineOwner::reaches(scene, owner, *each))
        continue;
      PhTimeline looked = timeline;
      const int track =
          PhTimelineOwner::trackFor(looked, owner, *each, setup.path);
      if (isUnderWay(looked, track, setup.path, time))
        animator = each;
    }
    const bool isNew = !animator;
    if (isNew) {
      auto add = std::make_unique<PhAddComponentCommand>(node, setup.animator);
      add->execute();
      animator = setup.animator.get();
      const PhTimeline without = timeline;
      const bool isThere = animator->ownerNode() == node;
      const int track = isThere ? PhTimelineOwner::trackFor(
                                      timeline, owner, *animator, setup.path)
                                : -1;
      if (track < 0) {
        timeline = without;
        add->undo();
        if (isThere)
          PH_LOG_WARN("{}: an animation clip reaches only the first Text "
                      "Animator of a layer that is under its own. Use a "
                      "Timeline to put more than one motion on this text",
                      node->name());
        return;
      }
      added.push_back(std::move(add));
    }

    PhMotionPresets::Subject subject;
    subject.progress = {setup.path, "float", {setup.from}};
    const PhMotionPresets::Preset preset{
        motion.id,
        motion.name,
        motion.kind,
        setup.seconds,
        {{PhMotionPresets::Of::Progress,
          {{0.0, setup.from, Linear}, {1.0, setup.to}}}}};
    const int track =
        PhTimelineOwner::trackFor(timeline, owner, *animator, setup.path);
    const auto keys =
        PhMotionPresets::put(timeline, track, time, preset, subject);
    // In a clip that says what it animates.
    if (isTimeline)
      nameTrack(timeline, track, *animator, motion);
    result.keys.insert(result.keys.end(), keys.begin(), keys.end());

    // The way it is to be set up; how far it is comes after.
    if (!isNew)
      for (const PhPropertyInfo &each : animator->typeInfo()->properties())
        if (each.name() != setup.path)
          settings.push_back({PhRef<PhObject>(animator), each.name(),
                              setup.animator->getProperty(each.name())});

    std::vector<std::pair<Animator *, int>> movers;
    if (motion.kind == Kind::Emphasis)
      movers.emplace_back(animator, track);
    else if (isTimeline)
      for (Animator *each : animatorsOf(*node))
        if (kindOf(*each) != Kind::Emphasis)
          if (const int its =
                  PhTimelineOwner::trackOf(timeline, *each, "progress");
              its >= 0)
            movers.emplace_back(each, its);
    if (motion.kind != Kind::Emphasis && isTimeline) {
      std::vector<Mover> all;
      for (const auto &[each, its] : movers)
        all.push_back({its, each->leaving()});
      join(timeline, all);
    }

    const auto show = [&](Animator *each, const char *path, PhVariant value) {
      if (isNew && each == animator)
        each->setProperty(path, value);
      else
        settings.push_back({PhRef<PhObject>(each), path, std::move(value)});
    };
    if (isOnlyShown) {
      const double rest = motion.kind == Kind::In ? setup.to : setup.from;
      show(animator, setup.path.c_str(), PhVariant(static_cast<float>(rest)));
      return;
    }
    for (const auto &[each, its] : movers)
      if (auto value = valueAt(timeline, its, pathOf(*each), time))
        show(each, pathOf(*each), std::move(*value));
  };

  auto edits = PhTimelineOwner::edited(
      scene, owner, [&](PhScene &, PhTimeline &timeline) {
        for (const std::string &id : objectIds)
          if (PhObject *object = scene.findObjectById(id))
            if (PhTextLayerComponent *text = textOf(*object))
              put(timeline, *text);
        return !result.keys.empty();
      });
  std::erase_if(edits, [](const PhScenePropertyEdit &edit) {
    const auto *node = dynamic_cast<PhNode *>(edit.target.get());
    return node && node->isPropertyLocked(edit.name);
  });
  auto step = std::make_unique<PhPutTextMotion>(name);
  // Each knows what it changes from while all is as it is now.
  std::vector<std::unique_ptr<PhCommand>> sets;
  if (!edits.empty()) {
    edits.insert(edits.end(), std::make_move_iterator(settings.begin()),
                 std::make_move_iterator(settings.end()));
    for (PhScenePropertyEdit &edit : edits)
      sets.push_back(std::make_unique<PhSetPropertyCommand>(
          edit.target.get(), std::move(edit.name), std::move(edit.value)));
  }
  for (const auto &add : std::views::reverse(added))
    add->undo();
  if (sets.empty()) {
    result.keys.clear();
    return result;
  }
  for (auto &add : added)
    step->add(std::move(add));
  for (auto &set : sets)
    step->add(std::move(set));
  result.step = std::move(step);
  return result;
}

} // namespace PhTextMotions
