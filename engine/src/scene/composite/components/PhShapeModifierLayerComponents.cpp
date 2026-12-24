#include "scene/composite/components/PhShapeModifierLayerComponents.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <numbers>

namespace {

// How far a line in place of a curve may be off, in pixels of the layer.
constexpr float kTolerance = 0.02f;

float radians(float degrees) {
  return degrees * std::numbers::pi_v<float> / 180.0f;
}

// Turned and scaled about `anchor`, which goes to `to`.
PhVectorTransform placing(const PhVector2f &anchor, const PhVector2f &to,
                          float degrees, const PhVector2f &scale) {
  const float c = std::cos(radians(degrees)), s = std::sin(radians(degrees));
  const float a = c * scale.x(), b = s * scale.x(), d = -s * scale.y(),
              e = c * scale.y();
  return {a,
          b,
          d,
          e,
          to.x() - a * anchor.x() - d * anchor.y(),
          to.y() - b * anchor.x() - e * anchor.y()};
}

// The shape that is drawn on a layer, if any.
PhShapeLayerComponent *shapeOn(const PhLayer &layer) {
  return layer.getEnabledComponent<PhShapeLayerComponent>();
}
// What has a picture of its own is not looked into.
bool isApart(const PhLayer &layer) {
  return layer.getComponent<PhCanvasLayerComponent>() != nullptr;
}

} // namespace

// ── What all have ────────────────────────────────────────────────────────────

void PhShapeModifierLayerComponent::touch() {
  static std::atomic<uint64_t> last{0};
  _revision = ++last;
}
void PhShapeModifierLayerComponent::change(float &held, float value,
                                           const char *property) {
  if (std::isfinite(value))
    change<float>(held, value, property);
}
void PhShapeModifierLayerComponent::change(PhVector2f &held,
                                           const PhVector2f &value,
                                           const char *property) {
  if (std::isfinite(value.x()) && std::isfinite(value.y()))
    change<PhVector2f>(held, value, property);
}

// ── Of the outline ───────────────────────────────────────────────────────────

void PhShapeTrimLayerComponent::modify(Content &content) {
  content.path =
      PhPathEdits::trimmed(content.path, std::min(_start, _end) + _offset,
                           std::max(_start, _end) + _offset, !_asOne);
}

void PhShapeRoundLayerComponent::modify(Content &content) {
  content.path = PhPathEdits::rounded(content.path, _radius);
}

void PhShapeOffsetLayerComponent::setMiterLimit(float limit) {
  change(_miterLimit, std::max(limit, 1.0f), "miterLimit");
}
void PhShapeOffsetLayerComponent::modify(Content &content) {
  content.path =
      PhPathEdits::grown(content.path, _amount, _join, _miterLimit, kTolerance);
}

void PhShapeWiggleLayerComponent::setAmount(float pixels) {
  change(_amount, std::max(pixels, 0.0f), "amount");
}
void PhShapeWiggleLayerComponent::setSpacing(float pixels) {
  change(_spacing, std::max(pixels, 1.0f), "spacing");
}
void PhShapeWiggleLayerComponent::setSpeed(float speed) {
  if (_speed == speed || !std::isfinite(speed))
    return;
  // Does not change where they are now.
  _speed = speed;
  notifyPropertyChanged("speed");
}
void PhShapeWiggleLayerComponent::onRewind() {
  _lastStep.reset();
  if (_gone == 0.0)
    return;
  _gone = 0.0;
  touch();
}
void PhShapeWiggleLayerComponent::lookAround() {
  const PhScene *scene = layer() ? layer()->scene() : nullptr;
  if (_speed == 0.0f || !scene) {
    _lastStep.reset();
    return;
  }
  const double now = scene->contentTime();
  const double by = _lastStep ? (now - *_lastStep) * _speed : 0.0;
  _lastStep = now;
  if (by == 0.0)
    return;
  _gone += by;
  if (_amount > 0.0f)
    touch();
}
void PhShapeWiggleLayerComponent::modify(Content &content) {
  content.path = PhPathEdits::restless(
      content.path, {_amount, _spacing, _smooth, _seed, _gone + _phase});
}

// ── Several of it ────────────────────────────────────────────────────────────

void PhShapeRepeaterLayerComponent::setCopies(int count) {
  change(_copies, std::clamp(count, 1, kMostCopies), "copies");
}
void PhShapeRepeaterLayerComponent::setScale(const PhVector2f &scale) {
  // There is no part of a step to the other side.
  change(_scale,
         PhVector2f(std::max(scale.x(), 0.0f), std::max(scale.y(), 0.0f)),
         "scale");
}
void PhShapeRepeaterLayerComponent::setStartOpacity(float opacity) {
  change(_startOpacity, std::clamp(opacity, 0.0f, 1.0f), "startOpacity");
}
void PhShapeRepeaterLayerComponent::setEndOpacity(float opacity) {
  change(_endOpacity, std::clamp(opacity, 0.0f, 1.0f), "endOpacity");
}
void PhShapeRepeaterLayerComponent::repeat(std::vector<Copy> &copies,
                                           const PhVector2f &size) const {
  const std::vector<Copy> before = std::exchange(copies, {});
  const PhVector2f anchor(_anchor.x() * size.x(), _anchor.y() * size.y());
  for (int i = 0; i < _copies; ++i) {
    const int which = _under ? _copies - 1 - i : i;
    const float steps = _offset + static_cast<float>(which);
    const PhVectorTransform to =
        placing(anchor, PhVector2f(anchor + _move * steps), _rotation * steps,
                {std::pow(_scale.x(), steps), std::pow(_scale.y(), steps)});
    if (!std::ranges::all_of(to, [](float m) { return std::isfinite(m); }))
      continue;
    const float along = _copies > 1 ? static_cast<float>(which) /
                                          static_cast<float>(_copies - 1)
                                    : 0.0f;
    const float opacity = std::lerp(_startOpacity, _endOpacity, along);
    for (const Copy &copy : before) {
      if (copies.size() >= static_cast<size_t>(kMostCopies) * 10)
        return;
      copies.push_back({PhVectorTransforms::joined(copy.places, to),
                        copy.opacity * opacity});
    }
  }
}

// ── With others ──────────────────────────────────────────────────────────────

PhShapeMergeLayerComponent::PhShapeMergeLayerComponent() {
  _status.setOwner(this);
}

bool PhShapeMergeLayerComponent::takes(const PhLayer &layer) {
  if (isApart(layer))
    return false;
  for (const PhLayer *above = layer.parent(); above && !isApart(*above);
       above = above->parent())
    if (shapeOn(*above)) {
      const auto *merge =
          above->getEnabledComponent<PhShapeMergeLayerComponent>();
      return merge && !merge->_showsParts;
    }
  return false;
}

void PhShapeMergeLayerComponent::collect(const PhLayer &under,
                                         const PhVectorTransform &places,
                                         std::vector<Part> &parts) const {
  for (size_t i = 0; i < under.childCount(); ++i) {
    const PhLayer *child = under.getChild(i);
    if (!child || !child->isActiveInHierarchy() || isApart(*child))
      continue;
    // Its pivot is where it is, and where those under it go by.
    const PhVectorTransform to =
        PhVectorTransforms::joined(placing({0.0f, 0.0f}, child->position(),
                                           child->rotation(), child->scale()),
                                   places);
    if (PhShapeLayerComponent *shape = shapeOn(*child)) {
      const PhVector2f &size = child->size(), &pivot = child->pivot();
      parts.push_back({shape->bringUpToDate(), child,
                       PhVectorTransforms::joined({1.0f, 0.0f, 0.0f, 1.0f,
                                                   -pivot.x() * size.x(),
                                                   -pivot.y() * size.y()},
                                                  to)});
    } else {
      collect(*child, to, parts);
    }
  }
}

void PhShapeMergeLayerComponent::lookAround() {
  std::vector<Part> parts;
  if (const PhLayer *own = layer()) {
    const PhVector2f &size = own->size(), &pivot = own->pivot();
    collect(
        *own,
        {1.0f, 0.0f, 0.0f, 1.0f, pivot.x() * size.x(), pivot.y() * size.y()},
        parts);
  }
  if (parts == _parts)
    return;
  _parts = std::move(parts);
  touch();
}

void PhShapeMergeLayerComponent::modify(Content &content) {
  std::vector<PhVectorPath> paths;
  if (content.inside && !content.path.steps.empty())
    paths.push_back(content.path);
  size_t parts = 0;
  for (const Part &part : _parts) {
    const PhVectorPath inside = shapeOn(*part.layer)->insides();
    if (inside.steps.empty())
      continue;
    PhPathEdits::append(paths.emplace_back(), inside, part.places);
    ++parts;
  }
  if (parts == 0) {
    _status.report(PhDiagnostic::info(
        "Add layers with a filled Shape right under this one, to be parts of "
        "it."));
    return;
  }
  content.path = PhPathEdits::combined(paths, _operation, kTolerance);
  content.inside = true;
  _status.report(
      content.path.steps.empty()
          ? PhDiagnostic::info("Nothing is left of them.")
          : PhDiagnostic::ok(std::format("{} shapes.", paths.size())));
}

PH_REGISTRATION {
  const auto named = [](auto &type, const char *label, const char *what) {
    type.module("SceneComposite")
        .template constructor<>()
        .template base<PhShapeModifierLayerComponent>()
        .typeMeta(PhMeta::PresetCategory, "Composite")
        .typeMeta(PhMeta::RequiresComponents, "ShapeLayerComponent")
        .typeMeta(PhMeta::Label, label)
        .typeMeta(PhMeta::Description, what);
  };

  PhType<PhShapeModifierLayerComponent>("ShapeModifierLayerComponent")
      .module("SceneComposite")
      .base<PhLayerComponent>();

  using Trim = PhShapeTrimLayerComponent;
  PhType<Trim> trim("ShapeTrimLayerComponent");
  named(trim, "Shape Trim",
        "Leaves only a part of the outline, which its lines are then along. "
        "A fill is closed straight from its end to its beginning.");
  trim.property("start", &Trim::start, &Trim::setStart)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "As a part of its length: 0 to 1.")
      .property("end", &Trim::end, &Trim::setEnd)
      .meta(PhMeta::Step, 0.01)
      .property("offset", &Trim::offset, &Trim::setOffset)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Moves both along the outline: 1 is once around.")
      .property("asOne", &Trim::asOne, &Trim::setAsOne)
      .meta(PhMeta::Description,
            "Where there are several outlines, takes them as one after the "
            "other. Off, each has a part of its own.");

  using Round = PhShapeRoundLayerComponent;
  PhType<Round> round("ShapeRoundLayerComponent");
  named(round, "Shape Round Corners",
        "Rounds the corners of any outline, a drawn or a merged one too.");
  round.property("radius", &Round::radius, &Round::setRadius)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "In pixels of the layer, as far as there is room for it.");

  using Offset = PhShapeOffsetLayerComponent;
  PhType<Offset> offset("ShapeOffsetLayerComponent");
  named(offset, "Shape Offset",
        "Makes the shape larger or smaller by as much everywhere. A line that "
        "is not closed stays as it is.");
  offset.property("amount", &Offset::amount, &Offset::setAmount)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description,
            "In pixels of the layer: out, or in where it is less than 0.")
      .property("join", &Offset::join, &Offset::setJoin)
      .property("miterLimit", &Offset::miterLimit, &Offset::setMiterLimit)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::EditorVisibleWhen, "join")
      .meta(PhMeta::EditorVisibleEquals, Offset::Join::Miter)
      .meta(PhMeta::Description,
            "How far a pointed corner may reach out. Sharper ones are cut "
            "off.");

  using Wiggle = PhShapeWiggleLayerComponent;
  PhType<Wiggle> wiggle("ShapeWiggleLayerComponent");
  named(wiggle, "Shape Wiggle",
        "Has points along the outline move about by themselves.");
  wiggle.property("amount", &Wiggle::amount, &Wiggle::setAmount)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How far a point goes at most, in pixels of the layer.")
      .property("spacing", &Wiggle::spacing, &Wiggle::setSpacing)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "From one point to the next, in pixels. Corners are points too.")
      .property("smooth", &Wiggle::smooth, &Wiggle::setSmooth)
      .meta(PhMeta::Description,
            "Curves from one point to the next. Off, lines.")
      .property("speed", &Wiggle::speed, &Wiggle::setSpeed)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How many places a point goes to in a second. At 0 only the phase "
            "moves them.")
      .property("phase", &Wiggle::phase, &Wiggle::setPhase)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "With a speed of 0 and keys on this, they are at the same place "
            "each time.")
      .property("seed", &Wiggle::seed, &Wiggle::setSeed);

  using Repeater = PhShapeRepeaterLayerComponent;
  PhType<Repeater> repeater("ShapeRepeaterLayerComponent");
  named(repeater, "Shape Repeater",
        "Draws the shape with all its fills and lines several times, each a "
        "step further on. A second one repeats what the first makes: a row "
        "becomes a grid.");
  repeater.property("copies", &Repeater::copies, &Repeater::setCopies)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, Repeater::kMostCopies)
      .property("offset", &Repeater::offset, &Repeater::setOffset)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How many steps the first is from where the shape is.")
      .property("move", &Repeater::move, &Repeater::setMove)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description, "One step, in pixels of the layer.")
      .property("rotation", &Repeater::rotation, &Repeater::setRotation)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description, "One step, in degrees about the anchor.")
      .property("scale", &Repeater::scale, &Repeater::setScale)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How much larger each is than the one before.")
      .property("anchor", &Repeater::anchor, &Repeater::setAnchor)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "What they turn and are scaled about: 0 to 1 across the layer and "
            "up. Outside of it they go round in a ring.")
      .property("startOpacity", &Repeater::startOpacity,
                &Repeater::setStartOpacity)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .property("endOpacity", &Repeater::endOpacity, &Repeater::setEndOpacity)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .property("under", &Repeater::under, &Repeater::setUnder)
      .meta(PhMeta::Description,
            "Each lies under the one before, and not over it.");

  using Merge = PhShapeMergeLayerComponent;
  PhType<Merge> merge("ShapeMergeLayerComponent");
  named(merge, "Shape Merge",
        "Makes one shape of this one and those of the layers right under it: "
        "cuts them out, puts them together or leaves what they have in "
        "common. Move those layers, and the hole moves. A layer under it may "
        "have a Merge of its own.");
  merge.typeMeta(PhMeta::Unique)
      .beginEnum<Merge::Operation>("ShapeMergeOperation")
      .value("Union", Merge::Operation::Union)
      .value("Subtract", Merge::Operation::Subtract)
      .value("Intersect", Merge::Operation::Intersect)
      .value("Exclude", Merge::Operation::Exclude)
      .endEnum()
      .property("operation", &Merge::operation, &Merge::setOperation)
      .meta(PhMeta::Description,
            "Subtract takes them out of this one, or out of the first of them "
            "where this is a path without points. Union is what is in any of "
            "them, Intersect what is in all, and Exclude what is in one but "
            "not in two.")
      .property("showParts", &Merge::showsParts, &Merge::setShowsParts)
      .meta(PhMeta::Description,
            "Draws the shapes under it as well, to see where they are.")
      .readOnlyProperty("status", &Merge::status)
      .meta(PhMeta::Transient);
}