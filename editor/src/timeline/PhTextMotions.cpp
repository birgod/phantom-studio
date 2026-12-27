#include "timeline/PhTextMotions.hpp"

#include "timeline/PhTimelineOwner.hpp"
#include <animation/PhTimeline.hpp>
#include <core/PhCodePoints.hpp>
#include <font/PhTextLayout.hpp>
#include <font/PhTextNumber.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneNode.hpp>
#include <scene/composite/components/PhTextCounterLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>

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
using PhMotionSteps::Making;
using PhMotionSteps::valueAt;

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
                             : Animator::countOf(text.plainText(), unit);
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

// How a component of a text is keyed, if it is one of these.
std::optional<PhMotionSteps::Keyed> keyedOf(const PhComponent &component) {
  const auto *animator = dynamic_cast<const Animator *>(&component);
  if (!animator)
    return std::nullopt;
  if (animator->selection() == Animator::Selection::Range)
    return PhMotionSteps::Keyed{Kind::Emphasis, "offset"};
  return PhMotionSteps::Keyed{animator->leaving() ? Kind::Out : Kind::In,
                              "progress"};
}

// What the tracks of these are called.
std::vector<const char *> names() {
  std::vector<const char *> all{kCountUp};
  for (const Motion &motion : motions())
    all.push_back(motion.name);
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

Placed placed(PhScene &scene, PhObject *owner,
              const std::vector<std::string> &objectIds, const Motion &motion,
              Unit unit, double time, const std::string &name) {
  Placed result;
  if (!owner)
    return result;
  Making making;
  const auto put = [&](PhTimeline &timeline, PhTextLayerComponent &text) {
    PhSceneNode *node = text.ownerNode();
    if (!node || node->isLockedInHierarchy() || !takes(text, motion, unit))
      return;
    Setup setup = setupOf(motion, unit, text);
    making.put(scene, owner, timeline, *node,
               {.component = std::move(setup.animator),
                .name = motion.name,
                .kind = motion.kind,
                .path = setup.path,
                .from = setup.from,
                .to = setup.to,
                .seconds = setup.seconds,
                .names = names(),
                .keyed = keyedOf},
               time, result.keys);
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
  const std::vector<char32_t> points = phDecodeUtf8(text.plainText());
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
      PhMotionSteps::nameTrack(timeline, track, *counter, kCountUp, names());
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
