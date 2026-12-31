#include "timeline/PhShineMotions.hpp"

#include "timeline/PhTimelineOwner.hpp"
#include "timeline/PhWipeMotions.hpp"
#include <animation/PhTimeline.hpp>
#include <scene/PhScene.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhSolidColorLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTextOutlineLayerComponent.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <utility>

namespace PhShineMotions {

namespace {

using PhMotionPresets::Kind;

constexpr double kSeconds = 1.0;
// Light on what is lighter than this is hardly seen.
constexpr float kLight = 0.75f;
constexpr float kDim = 0.4f;

// How light the lightest of what is drawn is, or nothing where that cannot be
// told by the colours it is set to, as of a picture.
std::optional<float> lightestOf(const PhLayer &layer) {
  float lightest = 0.0f;
  const auto *renderer = layer.getEnabledComponent<PhRendererLayerComponent>();
  if (renderer) {
    const PhColor tint = renderer->tint();
    bool isKnown = false;
    const auto include = [&](const PhColor &color) {
      isKnown = true;
      if (color.a * tint.a > 0.0f)
        lightest = std::max(lightest, 0.2126f * color.r * tint.r +
                                          0.7152f * color.g * tint.g +
                                          0.0722f * color.b * tint.b);
    };
    if (const auto *text = layer.getEnabledComponent<PhTextLayerComponent>()) {
      if (text->hasGradient())
        return std::nullopt;
      if (text->fill() != PhTextLayerComponent::Fill::None)
        include(text->color());
      if (text->hasOutline()) {
        if (text->hasOutlineGradient())
          return std::nullopt;
        include(text->outlineColor());
      }
      for (const auto *line :
           layer.getComponents<PhTextOutlineLayerComponent>()) {
        if (!line->isEnabled() || !line->isSeen())
          continue;
        if (line->hasGradient())
          return std::nullopt;
        include(line->lineColor());
      }
    }
    if (const auto *solid =
            layer.getEnabledComponent<PhSolidColorLayerComponent>())
      include(solid->color());
    if (const auto *shape =
            layer.getEnabledComponent<PhShapeLayerComponent>()) {
      if (shape->hasGradient())
        return std::nullopt;
      include(shape->fillColor());
      if (shape->lineWidth() > 0.0f)
        include(shape->lineColor());
    }
    if (!isKnown)
      return std::nullopt;
  }
  for (const PhLayer *child : layer.children()) {
    const auto its = lightestOf(*child);
    if (!its)
      return std::nullopt;
    lightest = std::max(lightest, *its);
  }
  return lightest;
}

} // namespace

std::optional<PhMotionSteps::Keyed> keyedOf(const PhComponent &component) {
  if (!dynamic_cast<const Shine *>(&component))
    return std::nullopt;
  return PhMotionSteps::Keyed{Kind::Emphasis, "progress"};
}

std::shared_ptr<Shine> shineFor(const PhLayer &layer) {
  auto shine = std::make_shared<Shine>();
  const PhMatrix4f place = PhWipeMotions::placeOf(layer);
  // What the band goes across, and not along, is what stays at right angles to
  // it, however the layer is stretched.
  const double turn = shine->angle() * std::numbers::pi / 180.0;
  const double x = std::cos(turn), y = std::sin(turn);
  const double inX = place(0, 0) * x + place(1, 0) * y;
  const double inY = place(0, 1) * x + place(1, 1) * y;
  // One that is popping in is of no size as yet.
  if (std::hypot(inX, inY) > 1e-9)
    shine->setAngle(
        static_cast<float>(std::atan2(inY, inX) * 180.0 / std::numbers::pi));
  if (lightestOf(layer).value_or(0.0f) > kLight)
    shine->setDim(kDim);
  return shine;
}

Placed placed(PhScene &scene, PhObject *owner,
              const std::vector<std::string> &objectIds, double time,
              const std::string &name) {
  Placed result;
  if (!owner)
    return result;
  PhMotionSteps::Making making;
  auto edits = PhTimelineOwner::edited(
      scene, owner, [&](PhScene &, PhTimeline &timeline) {
        std::vector<PhLayer *> done;
        for (const std::string &id : objectIds) {
          PhObject *object = scene.findObjectById(id);
          PhLayer *layer = object ? PhWipeMotions::layerOf(*object) : nullptr;
          if (!layer || layer->isLockedInHierarchy() ||
              std::ranges::find(done, layer) != done.end())
            continue;
          done.push_back(layer);
          making.put(scene, owner, timeline, *layer,
                     {.component = shineFor(*layer),
                      .name = kName,
                      .kind = Kind::Emphasis,
                      .path = "progress",
                      .seconds = kSeconds,
                      .easing = PhTweenEasing::EaseInOutSine,
                      .names = {kName},
                      .keyed = keyedOf,
                      .kept = {"color", "intensity", "width", "softness",
                               "angle", "dim"}},
                     time, result.keys);
        }
        return !result.keys.empty();
      });
  result.step = making.step(name, std::move(edits));
  if (!result.step)
    result.keys.clear();
  return result;
}

} // namespace PhShineMotions
