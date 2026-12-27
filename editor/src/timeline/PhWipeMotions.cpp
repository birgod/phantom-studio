#include "timeline/PhWipeMotions.hpp"

#include "timeline/PhTimelineOwner.hpp"
#include <animation/PhTimeline.hpp>
#include <scene/PhScene.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhShapeModifierLayerComponents.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <utility>

namespace PhWipeMotions {

namespace {

constexpr int kBlinds = 8;

const std::vector<Motion> &motions() {
  static const std::vector<Motion> all = {
      {.id = "wipeInLeft",
       .name = "Wipe from Left",
       .kind = Kind::In,
       .seconds = 0.7},
      {.id = "wipeInRight",
       .name = "Wipe from Right",
       .kind = Kind::In,
       .seconds = 0.7,
       .angle = 180.0f},
      {.id = "wipeInTop",
       .name = "Wipe from Top",
       .kind = Kind::In,
       .seconds = 0.7,
       .angle = -90.0f},
      {.id = "wipeInBottom",
       .name = "Wipe from Bottom",
       .kind = Kind::In,
       .seconds = 0.7,
       .angle = 90.0f},
      {.id = "wipeInMiddle",
       .name = "Wipe from the Middle",
       .kind = Kind::In,
       .seconds = 0.7,
       .wipe = Wipe::Kind::Middle},
      {.id = "wipeInIris",
       .name = "Wipe as a Circle",
       .kind = Kind::In,
       .seconds = 0.8,
       .wipe = Wipe::Kind::Iris},
      {.id = "wipeInClock",
       .name = "Wipe as a Clock",
       .kind = Kind::In,
       .seconds = 0.9,
       .wipe = Wipe::Kind::Clock,
       .angle = 90.0f},
      {.id = "wipeInBlinds",
       .name = "Wipe as Blinds",
       .kind = Kind::In,
       .seconds = 0.7,
       .angle = -90.0f,
       .bands = kBlinds},

      {.id = "wipeOutLeft",
       .name = "Wipe to Left",
       .kind = Kind::Out,
       .seconds = 0.6,
       .angle = 180.0f},
      {.id = "wipeOutRight",
       .name = "Wipe to Right",
       .kind = Kind::Out,
       .seconds = 0.6},
      {.id = "wipeOutTop",
       .name = "Wipe to Top",
       .kind = Kind::Out,
       .seconds = 0.6,
       .angle = 90.0f},
      {.id = "wipeOutBottom",
       .name = "Wipe to Bottom",
       .kind = Kind::Out,
       .seconds = 0.6,
       .angle = -90.0f},
      {.id = "wipeOutMiddle",
       .name = "Wipe to the Middle",
       .kind = Kind::Out,
       .seconds = 0.6,
       .wipe = Wipe::Kind::Middle,
       .reverse = true},
      {.id = "wipeOutIris",
       .name = "Wipe as a Circle",
       .kind = Kind::Out,
       .seconds = 0.7,
       .wipe = Wipe::Kind::Iris,
       .reverse = true},
      {.id = "wipeOutClock",
       .name = "Wipe as a Clock",
       .kind = Kind::Out,
       .seconds = 0.8,
       .wipe = Wipe::Kind::Clock,
       .angle = 90.0f},
      {.id = "wipeOutBlinds",
       .name = "Wipe as Blinds",
       .kind = Kind::Out,
       .seconds = 0.6,
       .angle = -90.0f,
       .bands = kBlinds},
  };
  return all;
}

} // namespace

std::optional<PhMotionSteps::Keyed> keyedOf(const PhComponent &component) {
  const auto *wipe = dynamic_cast<const Wipe *>(&component);
  if (!wipe)
    return std::nullopt;
  return PhMotionSteps::Keyed{wipe->leaving() ? Kind::Out : Kind::In,
                              "progress"};
}

std::vector<const char *> names() {
  std::vector<const char *> all;
  for (const Motion &motion : motions())
    all.push_back(motion.name);
  return all;
}

std::span<const Motion> all() { return motions(); }

const Motion *find(std::string_view id) {
  const auto it = std::ranges::find_if(
      motions(), [&](const Motion &motion) { return motion.id == id; });
  return it == motions().end() ? nullptr : &*it;
}

PhLayer *layerOf(PhObject &object) {
  auto *layer = dynamic_cast<PhLayer *>(PhTimelineOwner::nodeOf(&object));
  // A canvas is put together of what is in it, and a shape that is a part of
  // another is drawn by that.
  return layer && layer->parent() &&
                 !layer->getComponent<PhCanvasLayerComponent>() &&
                 !PhShapeMergeLayerComponent::takes(*layer)
             ? layer
             : nullptr;
}

PhMatrix4f placeOf(const PhLayer &layer) {
  for (const PhLayer *above = layer.parent(); above; above = above->parent())
    if (above->getComponent<PhCanvasLayerComponent>())
      return above->worldMatrix().inverse() * layer.worldMatrix();
  return layer.worldMatrix();
}

std::shared_ptr<Wipe> wipeFor(const Motion &motion, const PhLayer &layer) {
  auto wipe = std::make_shared<Wipe>();
  const PhMatrix4f place = placeOf(layer);
  // Its way in the layer: that turned back, and mirrored back.
  const double a = place(0, 0), b = place(0, 1);
  const double c = place(1, 0), d = place(1, 1);
  const double whole = a * d - b * c;
  double angle = motion.angle;
  // One that is popping in is of no size as yet.
  if (std::abs(whole) > 1e-9) {
    const double turn = angle * std::numbers::pi / 180.0;
    const double x = std::cos(turn) / whole, y = std::sin(turn) / whole;
    angle = std::atan2(a * y - c * x, d * x - b * y) * 180.0 / std::numbers::pi;
    angle = std::remainder(std::round(angle / 90.0) * 90.0, 360.0);
  }
  wipe->setKind(motion.wipe);
  wipe->setAngle(static_cast<float>(angle));
  wipe->setBands(motion.bands);
  // In a mirror a clock goes the other way round.
  wipe->setReverse(motion.reverse !=
                   (motion.wipe == Wipe::Kind::Clock && whole < 0.0));
  wipe->setLeaving(motion.kind == Kind::Out);
  wipe->setProgress(0.0f);
  return wipe;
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
        std::vector<PhLayer *> done;
        for (const std::string &id : objectIds) {
          PhObject *object = scene.findObjectById(id);
          PhLayer *layer = object ? layerOf(*object) : nullptr;
          if (!layer || layer->isLockedInHierarchy() ||
              std::ranges::find(done, layer) != done.end())
            continue;
          done.push_back(layer);
          making.put(scene, owner, timeline, *layer,
                     {.component = wipeFor(motion, *layer),
                      .name = motion.name,
                      .kind = motion.kind,
                      .path = "progress",
                      .seconds = motion.seconds,
                      .easing = PhTweenEasing::EaseInOutCubic,
                      .names = names(),
                      .keyed = keyedOf,
                      .kept = {"softness"}},
                     time, result.keys);
        }
        return !result.keys.empty();
      });
  result.step = making.step(name, std::move(edits));
  if (!result.step)
    result.keys.clear();
  return result;
}

} // namespace PhWipeMotions
