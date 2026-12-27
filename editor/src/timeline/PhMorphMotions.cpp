#include "timeline/PhMorphMotions.hpp"

#include "timeline/PhTimelineOwner.hpp"
#include <animation/PhAnimationValueAdapter.hpp>
#include <animation/PhTimeline.hpp>
#include <core/PhGradient.hpp>
#include <core/PhLog.hpp>
#include <core/PhVectorPath.hpp>
#include <scene/PhScene.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhShapeModifierLayerComponents.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <memory>
#include <numbers>
#include <optional>
#include <utility>

namespace PhMorphMotions {

namespace {

using Fill = Shape::Fill;
using Numbers = std::vector<double>;
namespace Transforms = PhVectorTransforms;

constexpr double kSeconds = 0.8;
constexpr double kKeyEpsilon = 1e-6;

// ── Shapes ───────────────────────────────────────────────────────────────────

const PhLayer *canvasOf(const PhLayer &layer) {
  const PhLayer *top = &layer;
  for (const PhLayer *above = layer.parent(); above; above = above->parent()) {
    top = above;
    if (above->getComponent<PhCanvasLayerComponent>())
      break;
  }
  return top;
}

double areaOf(const PhVectorShape2d &shape) {
  const auto points = shape.contour();
  double area = 0.0;
  for (size_t i = 0; i < points.size(); ++i) {
    const PhVector2f &a = points[i], &b = points[(i + 1) % points.size()];
    area +=
        static_cast<double>(a.x()) * b.y() - static_cast<double>(a.y()) * b.x();
  }
  return std::abs(area);
}

bool isClosed(const Shape &shape) {
  return shape.kind() != Shape::Kind::Path || shape.closed();
}

// What is drawn of it, in the layer's (0, 0)-(1, 1): with what its modifiers
// make of it, which the one that turns into it does not have.
PhVectorShape2d outlineOf(Shape &shape, const PhLayer &layer) {
  const PhVectorShape2d own = shape.asPath();
  const PhVector2f &size = layer.size();
  const bool isModified = std::ranges::any_of(
      layer.allComponents(), [](const PhLayerComponent *component) {
        const auto *modifier =
            dynamic_cast<const PhShapeModifierLayerComponent *>(component);
        return modifier && modifier->isEnabled() && !modifier->isRepeating();
      });
  if (!isModified || !(size.x() > 0.0f) || !(size.y() > 0.0f))
    return own;
  shape.bringUpToDate();
  const auto outlines = PhVectorShape2d::ofPath(shape.madePath());
  if (outlines.empty())
    return own;
  if (outlines.size() > 1)
    PH_LOG_WARN("{}: its shape is made of {} outlines. A shape turns into the "
                "largest of them only",
                layer.name(), outlines.size());
  const auto largest = std::ranges::max_element(outlines, {}, areaOf);
  PhVectorShape2d made = own;
  made.setOutline(largest->outline());
  return made.moved({1.0f / size.x(), 0.0f, 0.0f, 1.0f / size.y(), 0.0f, 0.0f});
}

// ── Where layers are ─────────────────────────────────────────────────────────

struct Placing {
  PhVector2f position, scale, size, pivot;
  double rotation = 0.0; // degrees

  // From its (0, 0)-(1, 1) to where its parent has it.
  PhVectorTransform transform() const {
    const PhVectorTransform rect{size.x(),
                                 0.0f,
                                 0.0f,
                                 size.y(),
                                 -pivot.x() * size.x(),
                                 -pivot.y() * size.y()};
    return Transforms::joined(
        rect, Transforms::placing({0.0f, 0.0f}, position,
                                  static_cast<float>(rotation), scale));
  }
};

PhVectorTransform flat(const PhMatrix4f &m) {
  return {m(0, 0), m(1, 0), m(0, 1), m(1, 1), m(0, 3), m(1, 3)};
}

// Where `to` is that a layer placed like `from` can be, but for what it cannot
// do, being skewed or mirrored. Nothing where either has no size.
std::optional<Placing> placedLike(const Placing &from,
                                  const PhVectorTransform &to) {
  const PhVector2f across(to[0], to[1]), up(to[2], to[3]);
  const float width = across.norm();
  if (!(width > 1e-6f) || !(std::abs(from.scale.x()) > 1e-6f) ||
      !(std::abs(from.scale.y()) > 1e-6f))
    return std::nullopt;
  const float height =
      std::abs(across.x() * up.y() - across.y() * up.x()) / width;
  if (!(height > 1e-6f) || !std::isfinite(width) || !std::isfinite(height))
    return std::nullopt;
  Placing made = from;
  made.size = {width / std::abs(from.scale.x()),
               height / std::abs(from.scale.y())};
  const double angle =
      std::atan2(across.y(), across.x()) * 180.0 / std::numbers::pi;
  // The shorter way round.
  made.rotation = from.rotation + std::remainder(angle - from.rotation, 360.0);
  made.position = {0.0f, 0.0f};
  const PhVector2f middle = Transforms::moved(made.transform(), {0.5f, 0.5f});
  made.position = Transforms::moved(to, {0.5f, 0.5f}) - middle;
  return made;
}

// ── One of them ──────────────────────────────────────────────────────────────

PhAnimationValueAdapter &adapterOf(const char *typeName) {
  auto *adapter = PhAnimationAdapterRegistry::find(typeName);
  return adapter ? *adapter : *PhAnimationAdapterRegistry::scalarFallback();
}

Numbers numbersOf(const PhColor &color) {
  return {color.r, color.g, color.b, color.a};
}
Numbers numbersOf(const PhVector2f &at) { return {at.x(), at.y()}; }
Numbers numbersOf(const PhGradient &gradient) {
  return adapterOf("Gradient")
      .numbersOf(PhVariant(std::make_shared<PhGradient>(gradient)));
}
Numbers numbersOf(const PhVectorShape2d &shape) {
  return adapterOf("VectorShape2d")
      .numbersOf(PhVariant(std::make_shared<PhVectorShape2d>(shape)));
}

bool isSame(const Numbers &a, const Numbers &b) {
  return std::ranges::equal(a, b, [](double x, double y) {
    return std::abs(x - y) <= 1e-5 * std::max({1.0, std::abs(x), std::abs(y)});
  });
}

struct Morph {
  PhTimeline &timeline;
  PhObject *owner;
  double time;
  PhKeyEdits::Keys &placed;
  std::vector<PhScenePropertyEdit> &settings;
  bool isOnlyShown;

  // How a property is at that time.
  PhVariant now(PhObject &object, const char *path) const {
    int track = -1;
    // Looking for it makes one where there is none.
    std::optional<PhTimeline> looked;
    if (PhTimelineOwner::isTimeline(owner))
      track = PhTimelineOwner::trackOf(timeline, object, path);
    else
      track = PhTimelineOwner::trackFor(looked.emplace(timeline), owner, object,
                                        path);
    if (track >= 0 && track < std::ssize(timeline.tracks()))
      if (auto value = PhMotionSteps::valueAt(timeline, track, path, time))
        return std::move(*value);
    return object.getProperty(path);
  }
  Numbers now(PhObject &object, const char *path, const char *typeName) const {
    return adapterOf(typeName).numbersOf(now(object, path));
  }
  PhVector2f now2(PhObject &object, const char *path) const {
    const Numbers numbers = now(object, path, "Vector2f");
    return numbers.size() < 2 ? PhVector2f(0.0f, 0.0f)
                              : PhVector2f(static_cast<float>(numbers[0]),
                                           static_cast<float>(numbers[1]));
  }
  bool isKeyed(PhObject &object, const char *path) const {
    PhTimeline looked = timeline;
    const int track = PhTimelineOwner::trackFor(looked, owner, object, path);
    return track >= 0 && looked.tracks()[static_cast<size_t>(track)].keys(path);
  }

  void set(PhObject &object, const char *path, PhVariant value) {
    settings.push_back({PhRef<PhObject>(&object), path, std::move(value)});
  }

  // From the one to the other. What stays as it is gets none, but where it has
  // some already.
  bool key(PhObject &object, const char *path, const char *typeName,
           const Numbers &from, const Numbers &to) {
    if (from.empty() || to.empty() ||
        (isSame(from, to) && !isKeyed(object, path)))
      return true;
    const int track = PhTimelineOwner::trackFor(timeline, owner, object, path);
    if (track < 0)
      return false;
    auto tracks = timeline.tracks();
    auto &clips = tracks[static_cast<size_t>(track)].clips;
    PhTimelineClip &clip = tracks[static_cast<size_t>(track)].clipToKeyAt(time);
    const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
    const double begin = std::max(0.0, clip.localTime(time));
    double end = begin + kSeconds * scale;
    clip.reachTo(end);
    PhAnimationTrack &property = clip.animation.track(path, typeName);
    if (property.typeName() != typeName)
      return false;
    const PhAnimationValueAdapter &adapter = adapterOf(typeName);
    auto first = adapter.keysOf(from, begin, PhKeyInterp::Eased);
    auto last = adapter.keysOf(to, end, PhKeyInterp::Auto);
    property.ensureChannels(first.size());
    for (size_t c = 0; c < first.size(); ++c) {
      PhAnimationChannel &channel = property.channel(c);
      std::vector<PhKeyframe> keys = channel.keys();
      const auto leadsOn = [](const PhKeyframe &key) {
        return key.interp == PhKeyInterp::Eased ||
               key.interp == PhKeyInterp::Handles;
      };
      // One that is under way ends here.
      double until = end;
      for (size_t i = 1; i < keys.size(); ++i)
        if (leadsOn(keys[i - 1]) && keys[i - 1].time < begin - kKeyEpsilon &&
            keys[i].time > begin + kKeyEpsilon)
          until = std::max(until, keys[i].time);
      std::erase_if(keys, [&](const PhKeyframe &key) {
        return key.time > begin - kKeyEpsilon && key.time < until + kKeyEpsilon;
      });
      // What it came to it stays at, and is not worked out on a way to itself.
      const auto after = std::ranges::find_if(
          keys, [&](const PhKeyframe &key) { return key.time > begin; });
      if (after == keys.end() && !keys.empty() && !leadsOn(keys.back()))
        keys.back().interp = PhKeyInterp::Constant;
      channel.setKeys(std::move(keys));
      first[c].ease.easing = PhTweenEasing::EaseInOutCubic;
      channel.insertKey(first[c]);
      channel.insertKey(last[c]);
    }
    const auto index = static_cast<int>(&clip - clips.data());
    placed.push_back({track, index, path, begin});
    placed.push_back({track, index, path, end});
    timeline.setTracks(std::move(tracks));
    if (!isOnlyShown)
      set(object, path, adapter.compose(from));
    return true;
  }

  Placing placingOf(PhLayer &layer) const {
    const Numbers rotation = now(layer, "rotation", "float");
    return {now2(layer, "position"), now2(layer, "scale"), now2(layer, "size"),
            now2(layer, "pivot"), rotation.empty() ? 0.0 : rotation[0]};
  }

  // A fill or a line that is of one colour and is to be the other's gradient
  // has that at once, all of its own colour; and back.
  void keyFill(Shape &shape, const Shape &like) {
    const auto opacityOf = [](const Shape &of, float opacity) {
      return of.fill() == Fill::None ? 0.0 : static_cast<double>(opacity);
    };
    const Numbers opacity = now(shape, "fillOpacity", "float");
    key(shape, "fillOpacity", "float",
        {opacityOf(shape, opacity.empty()
                              ? 1.0f
                              : static_cast<float>(opacity.front()))},
        {opacityOf(like, like.fillOpacity())});
    if (like.fill() == Fill::None)
      return;
    const auto flatOf = [](const PhColor &color) {
      return PhGradient({{0.0f, color}, {1.0f, color}});
    };
    const auto keyEnds = [&] {
      for (const auto &[path, to] :
           {std::pair{"gradientStart", like.gradientStart()},
            {"gradientEnd", like.gradientEnd()},
            {"gradientFocus", like.gradientFocus()}})
        key(shape, path, "Vector2f", now(shape, path, "Vector2f"),
            numbersOf(to));
      key(shape, "gradientAspect", "float",
          now(shape, "gradientAspect", "float"), {like.gradientAspect()});
    };
    const auto takeEnds = [&] {
      for (const char *path : {"gradientStart", "gradientEnd", "gradientFocus",
                               "gradientAspect", "gradientSpread"})
        set(shape, path, like.getProperty(path));
    };
    const Numbers color = now(shape, "fillColor", "Color");
    const PhColor own = color.size() < 4
                            ? shape.fillColor()
                            : PhColor(static_cast<float>(color[0]),
                                      static_cast<float>(color[1]),
                                      static_cast<float>(color[2]),
                                      static_cast<float>(color[3]));
    if (shape.fill() == Fill::None) {
      set(shape, "fill", like.getProperty("fill"));
      set(shape, "fillColor", like.getProperty("fillColor"));
      set(shape, "fillGradient", like.getProperty("fillGradient"));
      takeEnds();
    } else if (shape.hasGradient()) {
      key(shape, "fillGradient", "Gradient",
          now(shape, "fillGradient", "Gradient"),
          numbersOf(like.hasGradient() ? like.fillGradient()
                                       : flatOf(like.fillColor())));
      if (like.fill() == shape.fill())
        keyEnds();
    } else if (!like.hasGradient()) {
      key(shape, "fillColor", "Color", numbersOf(own),
          numbersOf(like.fillColor()));
    } else if (isKeyed(shape, "fillColor")) {
      // It needs its colour before this.
      key(shape, "fillColor", "Color", numbersOf(own),
          numbersOf(like.fillGradient().color(0.5f)));
    } else {
      set(shape, "fill", like.getProperty("fill"));
      takeEnds();
      key(shape, "fillGradient", "Gradient", numbersOf(flatOf(own)),
          numbersOf(like.fillGradient()));
    }
  }

  // `larger`: how much larger a pixel of the other's layer is than one of this.
  void keyLine(Shape &shape, const Shape &like, double larger) {
    const Numbers width = now(shape, "lineWidth", "float");
    const bool has = !width.empty() && width[0] > 0.0;
    const bool gets = like.lineWidth() > 0.0f;
    key(shape, "lineWidth", "float", width, {like.lineWidth() * larger});
    if (gets)
      key(shape, "lineColor", "Color",
          has ? now(shape, "lineColor", "Color") : numbersOf(like.lineColor()),
          numbersOf(like.lineColor()));
    if (gets && !has && !isKeyed(shape, "lineColor"))
      set(shape, "lineColor", like.getProperty("lineColor"));
  }

  void turn(Shape &shape, PhLayer &layer, const Plain *plain, Shape *like,
            PhLayer *other) {
    PhVectorShape2d from = shape.asPath();
    if (isKeyed(shape, "vectorShape"))
      if (const auto is = now(shape, "vectorShape").getAs<PhVectorShape2d>())
        from = *is;
    PhVectorShape2d to = from;
    if (plain) {
      if (!isClosed(shape))
        return;
      Shape made;
      made.setKind(plain->kind);
      if (plain->points > 0)
        made.setPoints(plain->points);
      const auto bounds = from.path().bounds(Transforms::kIdentity);
      PhVectorTransform fits = Transforms::kIdentity;
      if (bounds) {
        const PhVector2f size = bounds->most - bounds->least;
        if (size.x() > 1e-6f && size.y() > 1e-6f)
          fits = {size.x(),         0.0f, 0.0f, size.y(), bounds->least.x(),
                  bounds->least.y()};
      }
      to.setOutline(made.asPath().moved(fits).outline());
    } else {
      if (isClosed(shape) != isClosed(*like))
        return;
      to = outlineOf(*like, *other);
      const Placing own = placingOf(layer);
      Placing goes = own;
      const PhVectorTransform there = flat(other->worldMatrix());
      const PhRectf rect = other->localBounds();
      PhVectorTransform target =
          Transforms::joined({rect.width(), 0.0f, 0.0f, rect.height(),
                              rect.min().x(), rect.min().y()},
                             there);
      const PhVectorTransform above = layer.parent()
                                          ? flat(layer.parent()->worldMatrix())
                                          : Transforms::kIdentity;
      const auto back = Transforms::inverted(above);
      if (!back)
        return;
      target = Transforms::joined(target, *back);
      const bool canMove = !layer.isPlaced() &&
                           !layer.isPropertyLocked("position") &&
                           !layer.isPropertyLocked("size") &&
                           !layer.isPropertyLocked("rotation");
      if (canMove)
        goes = placedLike(own, target).value_or(own);
      // What the layer does not do its path does.
      const auto rest = Transforms::inverted(goes.transform());
      if (!rest)
        return;
      const PhVectorTransform left = Transforms::joined(target, *rest);
      if (!isSame(Numbers(left.begin(), left.end()),
                  Numbers(Transforms::kIdentity.begin(),
                          Transforms::kIdentity.end())))
        to = to.moved(left);
      if (!keyPath(shape, layer, from, to))
        return;
      if (canMove) {
        key(layer, "position", "Vector2f", numbersOf(own.position),
            numbersOf(goes.position));
        key(layer, "size", "Vector2f", numbersOf(own.size),
            numbersOf(goes.size));
        key(layer, "rotation", "float", {own.rotation}, {goes.rotation});
      }
      key(layer, "opacity", "float", now(layer, "opacity", "float"),
          {other->opacity()});
      keyFill(shape, *like);
      const float scale =
          std::sqrt(std::abs(own.scale.x() * own.scale.y()) *
                    std::abs(above[0] * above[3] - above[1] * above[2]));
      keyLine(shape, *like,
              scale > 1e-6f ? Transforms::scaleOf(there) / scale : 1.0);
      return;
    }
    keyPath(shape, layer, from, to);
  }

  bool keyPath(Shape &shape, const PhLayer &layer, const PhVectorShape2d &from,
               const PhVectorShape2d &to) {
    const auto [first, last] = PhVectorShape2d::matched(from, to);
    const size_t had = settings.size();
    if (!key(shape, "vectorShape", "VectorShape2d", numbersOf(first),
             numbersOf(last))) {
      PH_LOG_WARN("{}: the animation clip does not reach its Shape",
                  layer.name());
      return false;
    }
    if (shape.kind() != Shape::Kind::Path) {
      Shape path;
      path.setKind(Shape::Kind::Path);
      settings.insert(
          settings.begin() + static_cast<std::ptrdiff_t>(had),
          {PhRef<PhObject>(&shape), "shape", path.getProperty("shape")});
      if (isOnlyShown)
        set(shape, "vectorShape",
            PhVariant(std::make_shared<PhVectorShape2d>(first)));
    }
    return true;
  }
};

std::vector<Shape *> shapesOf(PhScene &scene,
                              const std::vector<std::string> &objectIds) {
  std::vector<Shape *> shapes;
  for (const std::string &id : objectIds)
    if (PhObject *object = scene.findObjectById(id))
      if (Shape *shape = shapeOf(*object);
          shape && std::ranges::find(shapes, shape) == shapes.end())
        shapes.push_back(shape);
  return shapes;
}

} // namespace

std::span<const Plain> plain() {
  static const Plain all[] = {
      {"rectangle", "Rectangle", Shape::Kind::Rectangle},
      {"ellipse", "Ellipse", Shape::Kind::Ellipse},
      {"triangle", "Triangle", Shape::Kind::Polygon, 3},
      {"hexagon", "Hexagon", Shape::Kind::Polygon, 6},
      {"star", "Star", Shape::Kind::Star, 5},
  };
  return all;
}

Shape *shapeOf(PhObject &object) {
  auto *layer = dynamic_cast<PhLayer *>(PhTimelineOwner::nodeOf(&object));
  return layer ? layer->getEnabledComponent<Shape>() : nullptr;
}

std::vector<Other> othersFor(PhScene &scene,
                             const std::vector<std::string> &objectIds) {
  std::vector<Other> others;
  const std::vector<Shape *> shapes = shapesOf(scene, objectIds);
  if (shapes.empty())
    return others;
  const PhLayer *canvas = canvasOf(*shapes.front()->layer());
  const auto collect = [&](const auto &self, const PhLayer &under) -> void {
    for (PhLayer *layer : under.children()) {
      Shape *shape = layer->getEnabledComponent<Shape>();
      if (shape && std::ranges::find(shapes, shape) == shapes.end() &&
          !PhShapeMergeLayerComponent::takes(*layer) &&
          std::ranges::any_of(shapes, [&](const Shape *each) {
            return isClosed(*each) == isClosed(*shape);
          }))
        others.push_back({layer->id(), layer->name()});
      self(self, *layer);
    }
  };
  collect(collect, *canvas);
  return others;
}

bool takesPlain(PhScene &scene, const std::vector<std::string> &objectIds) {
  return std::ranges::any_of(
      shapesOf(scene, objectIds),
      [](const Shape *shape) { return isClosed(*shape); });
}

Placed placed(PhScene &scene, PhObject *owner,
              const std::vector<std::string> &objectIds,
              const std::string &into, double time, const std::string &name) {
  Placed result;
  const auto known = std::ranges::find_if(
      plain(), [&](const Plain &each) { return each.id == into; });
  const Plain *shape = known == plain().end() ? nullptr : &*known;
  PhObject *object = shape ? nullptr : scene.findObjectById(into);
  Shape *like = object ? shapeOf(*object) : nullptr;
  if (!owner || (!shape && !like))
    return result;
  PhLayer *other = like ? like->layer() : nullptr;
  std::vector<PhScenePropertyEdit> settings;
  auto edits = PhTimelineOwner::edited(
      scene, owner, [&](PhScene &, PhTimeline &timeline) {
        Morph morph{timeline,    owner,    std::max(time, 0.0),
                    result.keys, settings, PhTimelineOwner::canPreview(owner)};
        bool isAbove = false; // one of them is in the other
        for (Shape *each : shapesOf(scene, objectIds)) {
          PhLayer *layer = each->layer();
          if (each == like || layer->isLockedInHierarchy() ||
              each->isLockedInHierarchy())
            continue;
          morph.turn(*each, *layer, shape, like, other);
          for (const PhLayer *above = layer; above; above = above->parent())
            isAbove = isAbove || above == other;
        }
        if (!result.keys.empty() && other && other->isActive() && !isAbove)
          morph.set(*other, "active", PhVariant(false));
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

} // namespace PhMorphMotions
