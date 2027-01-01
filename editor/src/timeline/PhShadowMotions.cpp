#include "timeline/PhShadowMotions.hpp"

#include "timeline/PhTextMotions.hpp"
#include "timeline/PhTimelineOwner.hpp"
#include <animation/PhPreviewValues.hpp>
#include <animation/PhTimeline.hpp>
#include <core/PhLog.hpp>
#include <scene/PhScene.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <ranges>
#include <utility>

namespace PhShadowMotions {

namespace {

using PhMotionPresets::Kind;
using Style = Outline::Style;
using Text = PhTextLayerComponent;

const std::string kOffset = "offset";
constexpr const char *kType = "Vector2f";
constexpr float kNone = 1e-3f; // pixels

constexpr Motion kMotions[] = {
    {"shadowIn", "Shadow In", Kind::In, Style::Shadow, 0.6,
     PhTweenEasing::EaseOutCubic},
    {"shadowOut", "Shadow Out", Kind::Out, Style::Shadow, 0.5,
     PhTweenEasing::EaseInCubic},
    {"extrudeIn", "Extrude In", Kind::In, Style::Extrusion, 0.7,
     PhTweenEasing::EaseOutBack},
    {"extrudeOut", "Extrude Out", Kind::Out, Style::Extrusion, 0.6,
     PhTweenEasing::EaseInBack},
    {"shadowAround", "Turn Around", Kind::Emphasis, Style::Shadow, 2.5,
     PhTweenEasing::EaseInOutSine},
};

PhVariant variantOf(const PhVector2f &value) {
  return PhVariant(std::make_shared<PhVector2f>(value));
}
PhVector2f vectorOf(const PhVariant &value) {
  const auto vector = value.getAs<PhVector2f>();
  return vector ? *vector : PhVector2f(0.0f, 0.0f);
}

// ── One that suits a text ────────────────────────────────────────────────────

float lightOf(const PhColor &color) {
  return 0.2126f * color.r + 0.7152f * color.g + 0.0722f * color.b;
}
// Darker, or lighter where it is dark already, so that it is seen on whatever
// the letters are.
PhColor shadeOf(const PhColor &color) {
  const auto with = [&](float by, float more) {
    return PhColor(color.r * by + more, color.g * by + more,
                   color.b * by + more, 1.0f);
  };
  return lightOf(color) < 0.3f ? with(0.5f, 0.5f) : with(0.4f, 0.0f);
}

float offsetFor(const Text &text, Style style) {
  const float part = style == Style::Extrusion ? 0.1f : 0.07f;
  return std::max(std::round(static_cast<float>(text.fontSize()) * part), 1.0f);
}

std::vector<Outline *> outlinesOf(const Text &text) {
  std::vector<Outline *> all;
  if (const PhLayer *layer = text.layer())
    for (Outline *each : layer->getComponents<Outline>())
      if (each->isEnabled() && each->isSeen())
        all.push_back(each);
  return all;
}

// ── A motion ─────────────────────────────────────────────────────────────────

// How far it is moved without any of its motions.
PhVector2f restOf(const PhTimeline &timeline, PhObject *owner, const Text &text,
                  Outline &outline) {
  const PhVector2f own = PhPreviewValues::holds(outline, kOffset)
                             ? vectorOf(PhPreviewValues::own(outline, kOffset))
                             : outline.offset();
  // Where its keys set it for good it may be anywhere on its way.
  if (PhTimelineOwner::canPreview(owner) && own.norm() > kNone)
    return own;
  PhVector2f most(0.0f, 0.0f);
  for (const auto &numbers :
       PhMotionSteps::valuesOf(timeline, owner, outline, kOffset))
    if (const PhVector2f is(static_cast<float>(numbers[0]),
                            static_cast<float>(numbers[1]));
        is.norm() > most.norm() * 0.999f)
      most = is;
  if (most.norm() > kNone)
    return most;
  if (own.norm() > kNone)
    return own;
  const float off = offsetFor(text, outline.style());
  return {off, -off};
}

// Once around, clockwise and back to where it begins, a key for each eighth.
PhAnimationTrack around(const PhVector2f &from, double seconds) {
  constexpr int kKeys = 8;
  constexpr double kPi = std::numbers::pi;
  PhAnimationTrack made(kOffset, kType);
  made.ensureChannels(2);
  for (int i = 0; i <= kKeys; ++i) {
    // As EaseInOutSine has it.
    const double part = static_cast<double>(i) / kKeys;
    const double at = std::acos(1.0 - 2.0 * part) / kPi;
    const double turned = -2.0 * kPi * part;
    const double speed = -kPi * kPi * std::sin(kPi * at) / seconds;
    const double x = from.x() * std::cos(turned) - from.y() * std::sin(turned);
    const double y = from.x() * std::sin(turned) + from.y() * std::cos(turned);
    const auto key = [&](size_t channel, double value, double slope) {
      PhKeyframe made_(at * seconds, value, PhKeyInterp::Bezier);
      made_.inTangent = made_.outTangent = slope;
      made.channel(channel).insertKey(made_);
    };
    key(0, x, -y * speed);
    key(1, y, x * speed);
  }
  return made;
}

struct Putting {
  PhTimeline &timeline;
  PhObject *owner;
  double time;
  PhMotionSteps::Making &making;
  PhKeyEdits::Keys &placed;

  // `isNew`: nothing knows of it yet, and it can be set as it is to be.
  bool key(Outline &outline, const Motion &motion, const PhVector2f &rest,
           bool isNew) {
    const auto set = [&](const PhVector2f &value) {
      if (isNew)
        outline.setOffset(value);
      else
        making.settings.push_back(
            {PhRef<PhObject>(&outline), kOffset, variantOf(value)});
    };
    PhVector2f now = rest;
    if (motion.kind == Kind::In) {
      now = {0.0f, 0.0f};
    } else if (!isNew) {
      now = vectorOf(
          PhMotionSteps::valueOf(timeline, owner, outline, kOffset, time));
      if (!(now.norm() > kNone))
        now = rest;
    }
    const PhVector2f to = motion.kind == Kind::In    ? rest
                          : motion.kind == Kind::Out ? PhVector2f(0.0f, 0.0f)
                                                     : now;
    PhKeyEdits::Keys keys;
    if (!PhMotionSteps::put(timeline, owner, outline,
                            {.path = kOffset,
                             .typeName = kType,
                             .from = {now.x(), now.y()},
                             .to = {to.x(), to.y()},
                             .seconds = motion.seconds,
                             .easing = motion.easing},
                            time, keys)) {
      PH_LOG_WARN("{}: the animation clip does not reach its {}",
                  outline.layer()->name(),
                  PhTimelineOwner::componentName(outline).toStdString());
      return false;
    }
    if (motion.kind == Kind::Emphasis)
      keys = PhMotionSteps::fill(timeline, keys, kOffset, motion.seconds,
                                 {around(now, motion.seconds)});
    if (PhTimelineOwner::isTimeline(owner)) {
      std::vector<const char *> names;
      for (const Motion &each : kMotions)
        names.push_back(each.name);
      PhMotionSteps::nameTrack(timeline, keys.front().track, outline,
                               motion.name, names);
    }
    placed.insert(placed.end(), keys.begin(), keys.end());
    // Where that is only shown over what the scene is, that is to be the thing
    // as it is without the motion.
    if (!PhTimelineOwner::canPreview(owner))
      set(now);
    else if (isNew || !(outline.offset().norm() > kNone))
      set(rest);
    return true;
  }

  void put(const Text &text, const Motion &motion) {
    std::vector<Outline *> its;
    for (Outline *each : outlinesOf(text))
      if (motion.kind == Kind::Emphasis
              ? each->style() != Style::Line || each->offset().norm() > kNone
              : each->style() == motion.style)
        its.push_back(each);
    for (Outline *each : its)
      if (!each->isLockedInHierarchy() && !each->isPropertyLocked(kOffset))
        key(*each, motion, restOf(timeline, owner, text, *each), false);
    if (!its.empty())
      return;
    PhLayer *layer = text.layer();
    const auto made = outlineFor(text, motion.style);
    PhVector2f rest = made->offset();
    // A shadow is cast by all of it, and so under it and past it.
    size_t at = SIZE_MAX;
    if (motion.style == Style::Shadow)
      for (Outline *each : outlinesOf(text) | std::views::reverse)
        if (each->style() == Style::Extrusion) {
          rest += restOf(timeline, owner, text, *each);
          break;
        }
    if (motion.style == Style::Extrusion) {
      const auto components = layer->nodeComponents();
      const auto shadow = std::ranges::find_if(components, [](auto *each) {
        const auto *outline = dynamic_cast<const Outline *>(each);
        return outline && outline->style() == Style::Shadow;
      });
      if (shadow != components.end())
        at = static_cast<size_t>(shadow - components.begin());
    }
    if (making.add(timeline, owner, *layer, made, kOffset, at) < 0) {
      PH_LOG_WARN("{}: the animation clip does not reach a new {}",
                  layer->name(),
                  PhTimelineOwner::componentName(*made).toStdString());
      return;
    }
    key(*made, motion, rest, true);
  }
};

} // namespace

std::span<const Motion> all() { return kMotions; }

const Motion *find(std::string_view id) {
  const auto it = std::ranges::find_if(
      kMotions, [&](const Motion &motion) { return motion.id == id; });
  return it == std::end(kMotions) ? nullptr : &*it;
}

std::shared_ptr<Outline> outlineFor(const Text &text, Style style) {
  auto made = std::make_shared<Outline>();
  made->setStyle(style);
  made->setLineWidth(0.0f);
  const auto colorOf = [](bool hasGradient, const PhGradient &gradient,
                          const PhColor &color) {
    return hasGradient ? gradient.color(0.5f) : color;
  };
  PhColor edge = colorOf(text.hasGradient(), text.fillGradient(), text.color());
  PhColor shade = shadeOf(edge);
  if (text.hasOutline()) {
    edge = colorOf(text.hasOutlineGradient(), text.outlineGradient(),
                   text.outlineColor());
    if (text.fill() == Text::Fill::None)
      shade = shadeOf(edge);
  }
  for (const Outline *each : outlinesOf(text)) {
    if (each->style() == Style::Shadow && style == Style::Extrusion)
      continue;
    edge =
        colorOf(each->hasGradient(), each->lineGradient(), each->lineColor());
  }
  if (std::abs(lightOf(shade) - lightOf(edge)) < 0.12f)
    shade = shadeOf(edge);
  made->setLineColor(shade);
  const float off = offsetFor(text, style);
  made->setOffset({off, -off});
  return made;
}

Placed placed(PhScene &scene, PhObject *owner,
              const std::vector<std::string> &objectIds, const Motion &motion,
              double time, const std::string &name) {
  Placed result;
  if (!owner)
    return result;
  PhMotionSteps::Making making;
  auto edits = PhTimelineOwner::edited(
      scene, owner, [&](PhScene &, PhTimeline &timeline) {
        Putting putting{timeline, owner, std::max(time, 0.0), making,
                        result.keys};
        std::vector<const Text *> done;
        for (const std::string &id : objectIds) {
          PhObject *object = scene.findObjectById(id);
          const Text *text = object ? PhTextMotions::textOf(*object) : nullptr;
          if (!text || !text->layer() || text->layer()->isLockedInHierarchy() ||
              std::ranges::find(done, text) != done.end())
            continue;
          done.push_back(text);
          putting.put(*text, motion);
        }
        return !result.keys.empty();
      });
  result.step = making.step(name, std::move(edits));
  if (!result.step)
    result.keys.clear();
  return result;
}

} // namespace PhShadowMotions
