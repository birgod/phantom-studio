#include "timeline/PhTextMotions.hpp"

#include "timeline/PhTimelineOwner.hpp"
#include <animation/PhTimeline.hpp>
#include <command/component/PhAddComponentCommand.hpp>
#include <core/PhCodePoints.hpp>
#include <core/PhLog.hpp>
#include <font/PhTextLayout.hpp>
#include <font/PhTextNumber.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneNode.hpp>
#include <scene/composite/components/PhTextCounterLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>

#include <QString>
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace PhTextMotions {

namespace {

using enum PhTweenEasing;
using Unit = Animator::Unit;
using Order = Animator::Order;
using Counter = PhTextCounterLayerComponent;
using PhMotionSteps::valueAt;

constexpr double kKeyEpsilon = 1e-6;
// What is too short to be seen.
constexpr double kInstant = 1e-3;
// A long text does not take longer than this, or than so much typed.
constexpr double kLongest = 2.5;
constexpr double kLongestTyped = 10.0;

// Further than anything written in a line is high, in sizes of the font.
constexpr float kPastItsLine = 1.25f;

constexpr const char *kCountUp = "Count Up";
constexpr double kCountSeconds = 2.0;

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
      {.id = "revealUp",
       .name = "Reveal Up",
       .kind = Kind::In,
       .each = 0.7,
       .after = 0.04,
       .easing = EaseOutCubic,
       .position = {0.0f, -kPastItsLine},
       .masked = true},
      {.id = "revealDown",
       .name = "Reveal Down",
       .kind = Kind::In,
       .each = 0.7,
       .after = 0.04,
       .easing = EaseOutCubic,
       .position = {0.0f, kPastItsLine},
       .masked = true},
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
      {.id = "drawOn",
       .name = "Draw On",
       .kind = Kind::In,
       .each = 1.2,
       .after = 0.08,
       .easing = EaseInOutSine,
       .drawn = 0.0f},
      {.id = "drawOnMiddle",
       .name = "Draw On from the Middle",
       .kind = Kind::In,
       .each = 1.2,
       .after = 0.08,
       .easing = EaseInOutSine,
       .drawn = 0.0f,
       .drawnFrom = Animator::DrawnFrom::Middle},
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
      {.id = "hideUp",
       .name = "Hide Up",
       .kind = Kind::Out,
       .each = 0.6,
       .after = 0.04,
       .easing = EaseInCubic,
       .position = {0.0f, kPastItsLine},
       .masked = true},
      {.id = "hideDown",
       .name = "Hide Down",
       .kind = Kind::Out,
       .each = 0.6,
       .after = 0.04,
       .easing = EaseInCubic,
       .position = {0.0f, -kPastItsLine},
       .masked = true},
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
      {.id = "drawOff",
       .name = "Draw Off",
       .kind = Kind::Out,
       .each = 1.0,
       .after = 0.06,
       .easing = EaseInOutSine,
       .drawn = 0.0f,
       .drawnFrom = Animator::DrawnFrom::End},
      {.id = "drawBack",
       .name = "Draw Back",
       .kind = Kind::Out,
       .each = 1.0,
       .after = 0.06,
       .easing = EaseInOutSine,
       .drawn = 0.0f},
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

int countOf(const PhTextLayerComponent &text, Unit unit) {
  // Which lines there are is only known of a text that is wrapped.
  return unit == Unit::Lines ? text.lineCount()
                             : Animator::countOf(text.text(), unit);
}

// The words of a text with no spaces between them are its phrases.
Unit unitOf(const Motion &motion, Unit unit, const PhTextLayerComponent &text) {
  if (unit == Unit::Letters)
    return motion.types ? Unit::Characters : unit;
  return unit == Unit::Words &&
                 countOf(text, Unit::Phrases) > countOf(text, unit)
             ? Unit::Phrases
             : unit;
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

bool isUnderWay(const PhTimeline &timeline, int track, const std::string &path,
                double time) {
  return std::ranges::any_of(runsOf(timeline, track, path), [&](const Run &r) {
    return time > r.from - kKeyEpsilon && time < r.to - kKeyEpsilon;
  });
}

// ── The step ─────────────────────────────────────────────────────────────────

// What it is made of, while the scene is as it will be.
struct Making {
  // On their layers while the keys are made, as a clip names its targets by
  // where they are.
  std::vector<std::unique_ptr<PhCommand>> added;
  std::vector<PhScenePropertyEdit> settings;

  // The track for its keys; -1 when it cannot be there, and then it is not.
  int add(PhTimeline &timeline, PhObject *owner, PhSceneNode &node,
          const std::shared_ptr<PhComponent> &component,
          const std::string &path) {
    auto add = std::make_unique<PhAddComponentCommand>(&node, component);
    add->execute();
    if (component->ownerNode() != &node)
      return -1;
    const PhTimeline without = timeline;
    const int track =
        PhTimelineOwner::trackFor(timeline, owner, *component, path);
    if (track < 0) {
      timeline = without;
      add->undo();
      return -1;
    }
    added.push_back(std::move(add));
    return track;
  }

  // Has the scene as it was. None where `edits`, of the timeline, are none.
  std::unique_ptr<PhCommand> step(const std::string &name,
                                  std::vector<PhScenePropertyEdit> edits) {
    if (!edits.empty())
      edits.insert(edits.end(), std::make_move_iterator(settings.begin()),
                   std::make_move_iterator(settings.end()));
    return PhMotionSteps::stepOf(name, std::move(added), std::move(edits));
  }
};

// A text has a track for each of its motions, called what that is; one with a
// name somebody gave it keeps that.
void nameTrack(PhTimeline &timeline, int track, PhObject &animator,
               const char *motion) {
  auto tracks = timeline.tracks();
  std::string &name = tracks[static_cast<size_t>(track)].name;
  const std::string start =
      PhTimelineOwner::displayName(&animator).toStdString() + " › ";
  if (name != PhTimelineOwner::targetName(&animator).toStdString() &&
      name != start + kCountUp &&
      std::ranges::none_of(motions(), [&](const Motion &each) {
        return name == start + each.name;
      }))
    return;
  name = start + motion;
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

bool takes(const PhTextLayerComponent &text, const Motion &motion, Unit unit) {
  if (unit != Unit::Letters)
    return !motion.types && countOf(text, unitOf(motion, unit, text)) > 1;
  return countOf(text, unit) > 0;
}

Setup setupOf(const Motion &motion, Unit unit,
              const PhTextLayerComponent &text) {
  Setup setup;
  setup.animator = std::make_shared<Animator>();
  Animator &animator = *setup.animator;
  const auto size = static_cast<float>(text.fontSize());
  animator.setUnit(unitOf(motion, unit, text));
  animator.setOrder(motion.order);
  // A word in a column is higher than that: it comes from beside it, a line
  // before the one that is above it otherwise.
  const bool isBeside = motion.masked && text.isVertical();
  const PhVector2f way =
      isBeside ? PhVector2f(motion.position.y(), 0.0f) : motion.position;
  animator.setPosition(PhVector2f(way * size));
  animator.setRotation(motion.rotation);
  animator.setScale({motion.scale, motion.scale});
  animator.setOpacity(motion.opacity);
  animator.setLetterSpacing(motion.spacing * size);
  animator.setRecolors(motion.recolors);
  animator.setDrawn(motion.drawn);
  animator.setDrawnFrom(motion.drawnFrom);
  animator.setMasked(motion.masked);

  const int count = std::max(countOf(text, animator.unit()), 1);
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
  Making making;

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
      animator = setup.animator.get();
      if (making.add(timeline, owner, *node, setup.animator, setup.path) < 0) {
        PH_LOG_WARN("{}: an animation clip reaches only the first Text "
                    "Animator of a layer that is under its own. Use a "
                    "Timeline to put more than one motion on this text",
                    node->name());
        return;
      }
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
      nameTrack(timeline, track, *animator, motion.name);
    result.keys.insert(result.keys.end(), keys.begin(), keys.end());

    // The way it is to be set up; how far it is comes after.
    if (!isNew)
      for (const PhPropertyInfo &each : animator->typeInfo()->properties())
        if (each.name() != setup.path)
          making.settings.push_back({PhRef<PhObject>(animator), each.name(),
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
        making.settings.push_back(
            {PhRef<PhObject>(each), path, std::move(value)});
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
  result.step = making.step(name, std::move(edits));
  if (!result.step)
    result.keys.clear();
  return result;
}

std::vector<std::string> numbersOf(const PhTextLayerComponent &text) {
  std::vector<std::string> all;
  const std::vector<char32_t> points = phDecodeUtf8(text.text());
  for (const PhTextNumber &number :
       PhTextNumber::in({points.data(), points.size()}))
    all.push_back(phFromCodePoints(number.written()));
  return all;
}

Placed countedUp(PhScene &scene, PhObject *owner,
                 const std::vector<std::string> &objectIds, int number,
                 double time, const std::string &name) {
  static const std::string kPath = "progress";
  Placed result;
  if (!owner)
    return result;
  const bool isOnlyShown = PhTimelineOwner::canPreview(owner);
  Making making;

  const auto put = [&](PhTimeline &timeline, PhTextLayerComponent &text) {
    PhSceneNode *node = text.ownerNode();
    if (!node || node->isLockedInHierarchy() ||
        std::ssize(numbersOf(text)) < std::max(number, 1))
      return;
    // A layer has one at most.
    Counter *counter = nullptr;
    for (PhComponent *component : node->nodeComponents())
      if (auto *each = dynamic_cast<Counter *>(component))
        counter = each;
    const auto made = counter ? nullptr : std::make_shared<Counter>();
    if (made) {
      counter = made.get();
      counter->setNumber(number);
      if (making.add(timeline, owner, *node, made, kPath) < 0)
        return;
    } else if (counter->isLockedInHierarchy() ||
               !PhTimelineOwner::reaches(scene, owner, *counter)) {
      return;
    }
    const auto set = [&](const char *path, PhVariant value) {
      if (made)
        counter->setProperty(path, value);
      else
        making.settings.push_back(
            {PhRef<PhObject>(counter), path, std::move(value)});
    };

    PhMotionPresets::Subject subject;
    subject.progress = {kPath, "float", {0.0}};
    const PhMotionPresets::Preset preset{
        "countUp",
        kCountUp,
        Kind::In,
        kCountSeconds,
        {{PhMotionPresets::Of::Progress,
          {{0.0, 0.0, EaseOutCubic}, {1.0, 1.0}}}}};
    const int track =
        PhTimelineOwner::trackFor(timeline, owner, *counter, kPath);
    const auto keys =
        PhMotionPresets::put(timeline, track, time, preset, subject);
    if (PhTimelineOwner::isTimeline(owner))
      nameTrack(timeline, track, *counter, kCountUp);
    result.keys.insert(result.keys.end(), keys.begin(), keys.end());

    if (counter->number() != number)
      set("number", PhVariant(number));
    if (!counter->isEnabled())
      set("enabled", PhVariant(true));
    // Where that is only shown over what the scene is, that is the text as it
    // is written.
    if (isOnlyShown)
      set(kPath.c_str(), PhVariant(1.0f));
    else if (auto value = valueAt(timeline, track, kPath, time))
      set(kPath.c_str(), std::move(*value));
  };

  auto edits = PhTimelineOwner::edited(
      scene, owner, [&](PhScene &, PhTimeline &timeline) {
        for (const std::string &id : objectIds)
          if (PhObject *object = scene.findObjectById(id))
            if (PhTextLayerComponent *text = textOf(*object))
              put(timeline, *text);
        return !result.keys.empty();
      });
  result.step = making.step(name, std::move(edits));
  if (!result.step)
    result.keys.clear();
  return result;
}

} // namespace PhTextMotions
