#include "command/property/PhEditPathCommand.hpp"

#include "PhEngine.hpp"
#include "animation/PhAnimationBinding.hpp"
#include "animation/PhTimeline.hpp"
#include "command/PhCommandFollower.hpp"
#include "command/PhCommandServer.hpp"
#include "core/PhVectorPath.hpp"
#include "expression/PhObjectExpressions.hpp"
#include "render/PhVectorShape2d.hpp"
#include "scene/PhScene.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhAnimationLayerComponent.hpp"
#include "scene/composite/components/PhBlurLayerComponent.hpp"
#include "scene/composite/components/PhGlowLayerComponent.hpp"
#include "scene/composite/components/PhGroupLayerComponent.hpp"
#include "scene/composite/components/PhMotionBlurLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhShapeModifierLayerComponents.hpp"
#include "scene/composite/components/PhShapePartLayerComponents.hpp"
#include "scene/composite/components/PhShineLayerComponent.hpp"
#include "scene/composite/components/PhTimelineLayerComponent.hpp"
#include "scene/composite/components/PhWipeLayerComponent.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace {

// Whether the edit of that path makes a key of it, after which it is animated.
bool isKeyedByThis(PhShapeLayerComponent &shape) {
  const auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>();
  const auto follower = commands ? commands->follower() : nullptr;
  return follower && follower->follows(shape, "vectorShape");
}

// How far a side of the layer may be from the path that reaches to it: a
// straight line has half a pixel to both sides.
constexpr float kReachedPx = 0.75f;
// A change of less is none.
constexpr float kLeastPx = 0.01f;
// A layer has a size, however straight its path is.
constexpr float kLeastSize = 1.0f;

PhVariant valueOf(const PhVector2f &v) {
  return PhVariant(std::make_shared<PhVector2f>(v));
}
PhVariant valueOf(const PhVectorShape2d &path) {
  return PhVariant(std::make_shared<PhVectorShape2d>(path));
}

// Whether something in its scene gives `object` that property, now or as it
// plays.
bool isDriven(const PhObject &object, std::string_view property,
              const std::vector<PhObject *> &all) {
  // "size.x" is the size.
  const auto isIt = [&](std::string_view name) {
    return name.substr(0, name.find('.')) == property;
  };
  for (const auto &[key, entry] : PhObjectExpressions::of(object))
    if (isIt(PhObjectExpressions::Target(key).property))
      return true;
  for (const PhObject *each : all) {
    if (const auto *timeline =
            dynamic_cast<const PhTimelineLayerComponent *>(each)) {
      for (const PhTimelineTrack &track :
           timeline->player().activeTimeline().tracks())
        if (track.kind == PhTimelineTrackKind::Animation &&
            track.target == object.id())
          for (const PhTimelineClip &clip : track.clips)
            for (const PhAnimationTrack &keys : clip.animation.tracks())
              if (isIt(PhAnimationBinding(keys.path(), {}).property()))
                return true;
    } else if (const auto *animation =
                   dynamic_cast<const PhAnimationLayerComponent *>(each)) {
      if (animation->animates(object, property))
        return true;
    }
  }
  return false;
}

// What goes by the size of its layer in no other way than is seen to here.
bool isOfAShape(const PhLayerComponent &component) {
  const auto isAny = [&]<typename... Types>() {
    return (dynamic_cast<const Types *>(&component) || ...);
  };
  return component.hasFlag(PhComponentFlag::EditorOnly) ||
         isAny.template
         operator()<PhShapeLayerComponent, PhShapePartLayerComponent,
                    PhShapeModifierLayerComponent, PhRendererLayerComponent,
                    PhGroupLayerComponent, PhBlurLayerComponent,
                    PhGlowLayerComponent, PhMotionBlurLayerComponent,
                    PhWipeLayerComponent, PhShineLayerComponent,
                    PhTimelineLayerComponent, PhAnimationLayerComponent>();
}

// A place in the layer, 0 to 1 across it, that is to stay where it is.
struct Place {
  PhObject *object;
  const char *property;
  PhVector2f at;
};
std::vector<Place> placesOn(const PhLayer &layer) {
  std::vector<Place> places;
  const auto gradient = [&](auto &paint) {
    if (!paint.hasGradient())
      return;
    places.push_back({&paint, "gradientStart", paint.gradientStart()});
    places.push_back({&paint, "gradientEnd", paint.gradientEnd()});
  };
  for (auto *component : layer.allComponents())
    if (auto *shape = dynamic_cast<PhShapeLayerComponent *>(component))
      gradient(*shape);
    else if (auto *fill = dynamic_cast<PhShapeFillLayerComponent *>(component))
      gradient(*fill);
    else if (auto *line = dynamic_cast<PhShapeLineLayerComponent *>(component))
      gradient(*line);
    else if (auto *repeater =
                 dynamic_cast<PhShapeRepeaterLayerComponent *>(component))
      places.push_back({repeater, "anchor", repeater->anchor()});
  return places;
}

// Where the layer is to reach from and to, across itself as it is now; nothing
// where it is to stay as it is.
struct Box {
  PhVector2f least, most;
};
std::optional<Box> boxFor(const PhVector2f &size, const PhVectorShape2d &before,
                          const PhVectorShape2d &after) {
  const auto was = before.path().bounds(PhVectorTransforms::kIdentity);
  const auto is = after.path().bounds(PhVectorTransforms::kIdentity);
  if (!is || !(size.x() > 0.0f) || !(size.y() > 0.0f))
    return std::nullopt;
  Box box{{0.0f, 0.0f}, {1.0f, 1.0f}};
  bool isOther = false;
  for (int axis = 0; axis < 2; ++axis) {
    const float pixel = 1.0f / size[axis];
    float &least = box.least[axis], &most = box.most[axis];
    const auto reached = [&](float path, float side) {
      return std::abs(path - side) <= kReachedPx * pixel;
    };
    const float from = is->least[axis], to = is->most[axis];
    if (!std::isfinite(from) || !std::isfinite(to))
      return std::nullopt;
    least =
        was && reached(was->least[axis], least) ? from : std::min(from, least);
    most = was && reached(was->most[axis], most) ? to : std::max(to, most);
    if (const float lacks = kLeastSize * pixel - (most - least); lacks > 0.0f) {
      least -= lacks * 0.5f;
      most += lacks * 0.5f;
    }
    isOther = isOther || std::abs(least) > kLeastPx * pixel ||
              std::abs(most - 1.0f) > kLeastPx * pixel;
  }
  return isOther ? std::optional(box) : std::nullopt;
}

bool mayChange(const PhLayer &layer, const PhShapeLayerComponent &shape,
               const std::vector<Place> &places,
               const std::vector<PhObject *> &all) {
  if (layer.isPlaced() || layer.isPropertyLocked("size") ||
      layer.isPropertyLocked("pivot") || shape.fadeWidth() > 0.0f)
    return false;
  for (const auto *component : layer.allComponents())
    if (component && !isOfAShape(*component))
      return false;
  return !isDriven(shape, "vectorShape", all) &&
         !isDriven(layer, "size", all) && !isDriven(layer, "pivot", all) &&
         std::ranges::none_of(places, [&](const Place &place) {
           return isDriven(*place.object, place.property, all);
         });
}

// Whether the layer can have its pivot somewhere else without anything else
// being so.
bool mayTurnElsewhere(const PhLayer &layer,
                      const std::vector<PhObject *> &all) {
  if (layer.pivot() != PhVector2f(0.5f, 0.5f) || layer.childCount() > 0 ||
      layer.isPropertyLocked("position"))
    return false;
  return std::ranges::none_of(
      std::array{"position", "rotation", "scale"},
      [&](const char *property) { return isDriven(layer, property, all); });
}

} // namespace

PhEditPathCommand::PhEditPathCommand(PhShapeLayerComponent &shape,
                                     const PhVectorShape2d &before,
                                     uint64_t mergeKey) {
  PhVectorShape2d after = shape.vectorShape();
  const auto change = [&](PhObject *object, const char *property,
                          PhVariant from, PhVariant to) {
    _changes.emplace_back(object, property, std::move(from), std::move(to),
                          mergeKey);
  };

  PhLayer *layer = shape.layer();
  const auto box = layer ? boxFor(layer->size(), before, after) : std::nullopt;
  const auto all = box && layer->scene() ? layer->scene()->collectObjects()
                                         : std::vector<PhObject *>();
  const auto places = box ? placesOn(*layer) : std::vector<Place>();
  if (!box || isKeyedByThis(shape) || !mayChange(*layer, shape, places, all)) {
    change(&shape, "vectorShape", valueOf(before), valueOf(after));
    return;
  }

  const PhVector2f reach(box->most - box->least);
  const PhVector2f per(1.0f / reach.x(), 1.0f / reach.y());
  const auto scaled = [](const PhVector2f &a, const PhVector2f &b) {
    return PhVector2f(a.x() * b.x(), a.y() * b.y());
  };
  // The same place, across the layer as it will be.
  const auto there = [&](const PhVector2f &at) {
    return scaled(at - box->least, per);
  };
  auto knots = after.knots();
  for (PhSplineKnot2f &knot : knots) {
    knot.position = there(knot.position);
    knot.inTangent = scaled(knot.inTangent, per);
    knot.outTangent = scaled(knot.outTangent, per);
  }
  after.setKnots(std::move(knots));
  change(&shape, "vectorShape", valueOf(before), valueOf(after));

  const PhVector2f &size = layer->size();
  change(layer, "size", valueOf(size), valueOf(scaled(size, reach)));
  if (mayTurnElsewhere(*layer, all)) {
    const PhVector2f middle((box->least + box->most) * 0.5f);
    const PhVector2f by =
        scaled(scaled(middle - layer->pivot(), size), layer->scale());
    const PhVectorTransform turn = PhVectorTransforms::placing(
        {0.0f, 0.0f}, layer->position(), layer->rotation(), {1.0f, 1.0f});
    change(layer, "position", valueOf(layer->position()),
           valueOf(PhVectorTransforms::moved(turn, by)));
  } else {
    change(layer, "pivot", valueOf(layer->pivot()),
           valueOf(there(layer->pivot())));
  }
  for (const Place &place : places)
    change(place.object, place.property, valueOf(place.at),
           valueOf(there(place.at)));
}

void PhEditPathCommand::execute() {
  for (auto &change : _changes)
    change.execute();
}

void PhEditPathCommand::undo() {
  for (auto change = _changes.rbegin(); change != _changes.rend(); ++change)
    change->undo();
}

void PhEditPathCommand::forEachEdit(const EditVisitor &visit) const {
  for (const auto &change : _changes)
    change.forEachEdit(visit);
}

bool PhEditPathCommand::canMerge(const PhCommand *other) const {
  const auto *edit = dynamic_cast<const PhEditPathCommand *>(other);
  return edit && _changes.front().canMerge(&edit->_changes.front());
}

void PhEditPathCommand::mergeWith(PhCommand *other) {
  auto *edit = dynamic_cast<PhEditPathCommand *>(other);
  if (!edit)
    return;
  for (PhSetPropertyCommand &change : edit->_changes) {
    const auto same =
        std::ranges::find_if(_changes, [&](const PhSetPropertyCommand &mine) {
          return mine.canMerge(&change);
        });
    if (same != _changes.end())
      same->mergeWith(&change);
    else
      _changes.push_back(change);
  }
}
