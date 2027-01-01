#include "timeline/PhGradientMotions.hpp"

#include "timeline/PhFlowingKeys.hpp"
#include "timeline/PhTimelineOwner.hpp"
#include <animation/PhAnimationValueAdapter.hpp>
#include <animation/PhTimeline.hpp>
#include <core/PhLog.hpp>
#include <scene/PhScene.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhShapeModifierLayerComponents.hpp>
#include <scene/composite/components/PhShapePartLayerComponents.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTextOutlineLayerComponent.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <utility>

namespace PhGradientMotions {

namespace {

using Shape = PhShapeLayerComponent;

constexpr double kChange = 1.2;
// More than these are no picture anybody draws, and each gets a track.
constexpr size_t kMostLayers = 300;

PhGradient evenly(std::initializer_list<uint32_t> colors) {
  std::vector<PhGradientStop> stops;
  for (const uint32_t color : colors) {
    const auto part = [&](int shift) {
      return static_cast<float>(color >> shift & 0xff) / 255.0f;
    };
    stops.push_back({static_cast<float>(stops.size()) /
                         static_cast<float>(colors.size() - 1),
                     PhColor(part(16), part(8), part(0), 1.0f)});
  }
  return PhGradient(std::move(stops));
}

const std::vector<Scheme> &allSchemes() {
  static const std::vector<Scheme> all = {
      {"sunset", "Sunset", evenly({0x7a4bff, 0xff4e8a, 0xffb04d})},
      {"fire", "Fire", evenly({0xe0262b, 0xff7a1a, 0xffe14d})},
      {"gold", "Gold", evenly({0xa8691c, 0xf9dc8a, 0xc98a2b, 0xfff3c4})},
      {"forest", "Forest", evenly({0x1f9d55, 0x8bd450, 0xf0f59a})},
      {"ocean", "Ocean", evenly({0x1e6bff, 0x18b7e8, 0x7bf3dd})},
      {"neon", "Neon", evenly({0x00f0ff, 0x7a3cff, 0xff2bd6})},
      {"rainbow", "Rainbow",
       evenly({0xff4d4d, 0xffc233, 0x4ddb6b, 0x33b5ff, 0xa05bff})},
      {"silver", "Silver", evenly({0x8c96a3, 0xf7f9fb, 0xa5aeba, 0xffffff})},
  };
  return all;
}

// ── Colours ──────────────────────────────────────────────────────────────────

// Of a colour and one beside it on the wheel. Of white or a grey, which has
// none beside it, a scheme.
PhGradient gradientFrom(const PhColor &color) {
  const float most = std::max({color.r, color.g, color.b});
  const float least = std::min({color.r, color.g, color.b});
  const float range = most - least;
  if (!(range > 0.15f)) {
    std::vector<PhGradientStop> stops = allSchemes().front().gradient.stops();
    for (PhGradientStop &stop : stops)
      stop.color.a = color.a;
    return PhGradient(std::move(stops));
  }
  // In sixths of the wheel.
  float hue = most == color.r   ? (color.g - color.b) / range
              : most == color.g ? 2.0f + (color.b - color.r) / range
                                : 4.0f + (color.r - color.g) / range;
  hue += 1.0f;
  const auto at = [&](float from) {
    const float place = hue + from - 6.0f * std::floor((hue + from) / 6.0f);
    return least +
           range * std::clamp(std::abs(place - 3.0f) - 1.0f, 0.0f, 1.0f);
  };
  return PhGradient(
      {{0.0f, color}, {1.0f, PhColor(at(0.0f), at(4.0f), at(2.0f), color.a)}});
}

// Whether it goes on from its end to its start without an edge.
bool isClosed(const PhGradient &gradient) {
  const PhColor a = gradient.color(0.0f), b = gradient.color(1.0f);
  return std::abs(a.r - b.r) + std::abs(a.g - b.g) + std::abs(a.b - b.b) +
             std::abs(a.a - b.a) <
         0.02f;
}
PhGradient closed(const PhGradient &gradient) {
  std::vector<PhGradientStop> stops = gradient.stops();
  if (stops.empty() || isClosed(gradient))
    return gradient;
  const float count = static_cast<float>(stops.size());
  for (PhGradientStop &stop : stops)
    stop.position *= (count - 1.0f) / count;
  stops.push_back({1.0f, stops.front().color});
  return PhGradient(std::move(stops));
}

float mostOpacityOf(const PhGradient &gradient) {
  float most = 0.0f;
  for (const PhGradientStop &stop : gradient.stops())
    most = std::max(most, stop.color.a);
  return most;
}

std::vector<double> numbersOf(const PhVariant &value, const char *typeName) {
  const auto *known = PhAnimationAdapterRegistry::find(typeName);
  return (known ? *known : *PhAnimationAdapterRegistry::scalarFallback())
      .numbersOf(value);
}
// As a property that is one of several takes it.
PhVariant variantOf(Fill fill) { return PhVariant(static_cast<int64_t>(fill)); }
PhVariant variantOf(Spread spread) {
  return PhVariant(static_cast<int64_t>(spread));
}
PhVariant variantOf(PhGradient gradient) {
  return PhVariant(std::make_shared<PhGradient>(std::move(gradient)));
}

// ── What has them ────────────────────────────────────────────────────────────

// Those with a gradient, or else the one of a single colour that is most of it.
std::vector<Painted> partsOf(const PhLayer &layer) {
  std::vector<Painted> parts;
  if (!layer.getEnabledComponent<PhRendererLayerComponent>() ||
      PhShapeMergeLayerComponent::takes(layer))
    return parts;
  const auto *shape = layer.getEnabledComponent<Shape>();
  const auto *text = layer.getEnabledComponent<PhTextLayerComponent>();
  // An open path has no inside.
  const bool hasInside =
      shape && (shape->kind() != Shape::Kind::Path || shape->closed());
  for (PhLayerComponent *component : layer.allComponents()) {
    if (!component || !component->isEnabled())
      continue;
    const auto *line = dynamic_cast<PhShapeLineLayerComponent *>(component);
    const auto *around = dynamic_cast<PhTextOutlineLayerComponent *>(component);
    if (component == text || (line     ? shape && line->lineWidth() > 0.0f
                              : around ? text && around->isSeen()
                                       : hasInside))
      for (Painted &part : paintedBy(*component))
        if (part.fill != Fill::None)
          parts.push_back(std::move(part));
  }
  if (std::ranges::any_of(parts, &Painted::hasGradient)) {
    std::erase_if(parts,
                  [](const Painted &part) { return !part.hasGradient(); });
  } else if (parts.size() > 1) {
    const auto itself = std::ranges::find_if(parts, [&](const Painted &part) {
      return part.component == shape || part.component == text;
    });
    parts = {Painted(itself == parts.end() ? parts.back() : *itself)};
  }
  return parts;
}
void collect(const PhLayer &layer, std::vector<PhLayer *> &found) {
  for (PhLayer *child : layer.children()) {
    // What a prefab shows is made anew, and is the prefab's to colour.
    if (!child || !child->isActive() || child->hasFlag(PhNodeFlag::OfPrefab))
      continue;
    if (!partsOf(*child).empty())
      found.push_back(child);
    collect(*child, found);
  }
}
// The layer that is, or that has, an object, or else those under it.
std::vector<PhLayer *> layersOf(PhObject &object) {
  auto *layer = dynamic_cast<PhLayer *>(PhTimelineOwner::nodeOf(&object));
  std::vector<PhLayer *> found;
  if (!layer)
    return found;
  if (!partsOf(*layer).empty())
    found.push_back(layer);
  else
    collect(*layer, found);
  return found;
}

// ── A motion ─────────────────────────────────────────────────────────────────

struct Making {
  PhTimeline &timeline;
  PhObject *owner;
  double time;
  double end; // of the timeline, before anything was keyed
  PhKeyEdits::Keys &placed;
  std::vector<PhScenePropertyEdit> &settings;
  bool isOnlyShown;

  PhVariant at(const Painted &part, const std::string &path,
               double when) const {
    return PhMotionSteps::valueOf(timeline, owner, *part.component, path, when);
  }
  bool isKeyed(const Painted &part, const std::string &path) const {
    return PhMotionSteps::isKeyed(timeline, owner, *part.component, path);
  }
  void set(const Painted &part, const std::string &path, PhVariant value) {
    settings.push_back(
        {PhRef<PhObject>(part.component), path, std::move(value)});
  }
  bool key(const Painted &part, const std::string &path, const char *typeName,
           const PhVariant &from, const PhVariant &to, double seconds,
           PhTweenEasing easing) {
    if (PhMotionSteps::put(timeline, owner, *part.component,
                           {path, typeName, numbersOf(from, typeName),
                            numbersOf(to, typeName), seconds, easing},
                           time, placed)) {
      if (!isOnlyShown)
        set(part, path, from);
      return true;
    }
    PH_LOG_WARN("{}: the animation clip does not reach what fills it",
                part.component->layer()->name());
    return false;
  }

  PhColor colorOf(const Painted &part) const {
    const auto color = at(part, part.colorPath, time).getAs<PhColor>();
    return color ? *color : PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  }

  void flow(const Painted &part, bool back) {
    const std::string offset = part.offsetPath(), spreads = part.spreadPath();
    bool repeats = part.fill == Fill::Angular;
    if (!part.hasGradient()) {
      if (isKeyed(part, part.colorPath)) {
        PH_LOG_WARN("{}: its colour has keys, which a gradient would not go by",
                    part.component->layer()->name());
        return;
      }
      set(part, part.fillPath, variantOf(Fill::Linear));
      set(part, part.gradientPath, variantOf(gradientFrom(colorOf(part))));
      set(part, spreads, variantOf(Spread::Reflect));
    } else if (!repeats) {
      Spread spread = part.spread;
      if (spread == Spread::Pad) {
        const auto gradient =
            PhGradient::fromPlain(at(part, part.gradientPath, time));
        spread = spreadToFlow(gradient.value_or(PhGradient()),
                              isKeyed(part, part.gradientPath));
        set(part, spreads, variantOf(spread));
      }
      repeats = spread == Spread::Repeat;
    }
    const double round = repeats ? 1.0 : 2.0;
    const double now = at(part, offset, time).toDouble();
    const double first = at(part, offset, 0.0).toDouble();
    const double whole = back ? -round : round;
    const auto way = PhFlowingKeys::wayFor(whole, end - time, now - first);
    if (!key(part, offset, "float", PhVariant(static_cast<float>(now)),
             PhVariant(static_cast<float>(now + way.by)), way.seconds,
             PhTweenEasing::Linear))
      return;
    const PhKeyEdits::Key &from = placed[placed.size() - 2];
    PhFlowingKeys::note(*timeline.track(static_cast<size_t>(from.track))
                             .clips[static_cast<size_t>(from.clip)]
                             .animation.findTrack(offset),
                        from.time, placed.back().time, whole);
  }

  void change(const Painted &part, const Scheme &scheme) {
    using enum PhTweenEasing;
    if (part.hasGradient()) {
      const auto from = PhGradient::fromPlain(at(part, part.gradientPath, time))
                            .value_or(PhGradient());
      const bool goesOn =
          part.fill == Fill::Angular || part.spread == Spread::Repeat;
      const PhGradient to =
          goesOn && isClosed(from) ? closed(scheme.gradient) : scheme.gradient;
      key(part, part.gradientPath, "Gradient", variantOf(from),
          variantOf(faded(to, mostOpacityOf(from))), kChange, EaseInOutSine);
      return;
    }
    const PhColor from = colorOf(part);
    const PhGradient to = faded(scheme.gradient, from.a);
    if (isKeyed(part, part.colorPath)) {
      // It needs its colour before this.
      key(part, part.colorPath, "Color",
          PhVariant(std::make_shared<PhColor>(from)),
          PhVariant(std::make_shared<PhColor>(to.color(0.5f))), kChange,
          EaseInOutSine);
      return;
    }
    set(part, part.fillPath, variantOf(Fill::Linear));
    key(part, part.gradientPath, "Gradient",
        variantOf(PhGradient({{0.0f, from}, {1.0f, from}})), variantOf(to),
        kChange, EaseInOutSine);
  }
};

Placed placed(PhScene &scene, PhObject *owner,
              const std::vector<std::string> &objectIds, double time,
              const std::string &name,
              const std::function<void(Making &, const Painted &)> &put) {
  Placed result;
  if (!owner)
    return result;
  std::vector<PhLayer *> layers;
  for (const std::string &id : objectIds)
    if (PhObject *object = scene.findObjectById(id))
      for (PhLayer *layer : layersOf(*object))
        if (!layer->isLockedInHierarchy() &&
            std::ranges::find(layers, layer) == layers.end())
          layers.push_back(layer);
  if (layers.size() > kMostLayers) {
    PH_LOG_WARN("There are {} texts and shapes, and no more than {} get a "
                "motion at once",
                layers.size(), kMostLayers);
    return result;
  }
  std::vector<PhScenePropertyEdit> settings;
  auto edits = PhTimelineOwner::edited(
      scene, owner, [&](PhScene &, PhTimeline &timeline) {
        Making making{timeline,
                      owner,
                      std::max(time, 0.0),
                      timeline.effectiveDuration(),
                      result.keys,
                      settings,
                      PhTimelineOwner::canPreview(owner)};
        for (PhLayer *layer : layers)
          for (const Painted &part : partsOf(*layer))
            put(making, part);
        PhFlowingKeys::fit(timeline, &result.keys);
        return !result.keys.empty();
      });
  if (!edits.empty())
    edits.insert(edits.end(), std::make_move_iterator(settings.begin()),
                 std::make_move_iterator(settings.end()));
  result.step = PhMotionSteps::stepOf(name, {}, std::move(edits));
  if (!result.step)
    result.keys.clear();
  return result;
}

} // namespace

double Painted::round() const {
  if (!hasGradient())
    return 0.0;
  return fill == Fill::Angular || spread == Spread::Repeat ? 1.0
         : spread == Spread::Reflect                       ? 2.0
                                                           : 0.0;
}

std::vector<Painted> paintedBy(PhLayerComponent &component) {
  if (const auto *text = dynamic_cast<PhTextLayerComponent *>(&component)) {
    std::vector<Painted> all{{&component, text->fill(), text->gradientSpread(),
                              "fill", "color", "fillGradient"}};
    if (text->outlineWidth() > 0.0f)
      all.push_back({&component, text->outlineFill(),
                     text->outlineGradientSpread(), "outlineFill",
                     "outlineColor", "outlineGradient", "outlineGradient"});
    return all;
  }
  if (const auto *shape = dynamic_cast<Shape *>(&component))
    return {{&component, shape->fill(), shape->gradientSpread(), "fill",
             "fillColor", "fillGradient"}};
  if (const auto *fill = dynamic_cast<PhShapeFillLayerComponent *>(&component))
    return {{&component, fill->fill(), fill->gradientSpread(), "fill",
             "fillColor", "fillGradient"}};
  if (const auto *line = dynamic_cast<PhShapeLineLayerComponent *>(&component))
    return {{&component, line->paint(), line->gradientSpread(), "paint",
             "lineColor", "lineGradient"}};
  if (const auto *line =
          dynamic_cast<PhTextOutlineLayerComponent *>(&component))
    return {{&component, line->paint(), line->gradientSpread(), "paint",
             "lineColor", "lineGradient"}};
  return {};
}

Spread spreadToFlow(const PhGradient &gradient, bool isKeyed) {
  // To and fro it has no edges, whatever it is keyed to be.
  return !isKeyed && isClosed(gradient) ? Spread::Repeat : Spread::Reflect;
}

PhGradient faded(const PhGradient &gradient, float opacity) {
  std::vector<PhGradientStop> stops = gradient.stops();
  for (PhGradientStop &stop : stops)
    stop.color.a *= opacity;
  return PhGradient(std::move(stops));
}

std::span<const Scheme> schemes() { return allSchemes(); }

const Scheme *find(std::string_view id) {
  const auto it = std::ranges::find_if(
      allSchemes(), [&](const Scheme &scheme) { return scheme.id == id; });
  return it == allSchemes().end() ? nullptr : &*it;
}

bool takes(PhObject &object) { return !layersOf(object).empty(); }

Placed flowing(PhScene &scene, PhObject *owner,
               const std::vector<std::string> &objectIds, bool back,
               double time, const std::string &name) {
  return placed(
      scene, owner, objectIds, time, name,
      [back](Making &making, const Painted &part) { making.flow(part, back); });
}

Placed changed(PhScene &scene, PhObject *owner,
               const std::vector<std::string> &objectIds, const Scheme &scheme,
               double time, const std::string &name) {
  return placed(scene, owner, objectIds, time, name,
                [&scheme](Making &making, const Painted &part) {
                  making.change(part, scheme);
                });
}

} // namespace PhGradientMotions
