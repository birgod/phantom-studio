#include "timeline/PhMorphMotions.hpp"

#include "timeline/PhKeyCuts.hpp"
#include "timeline/PhMorphPieces.hpp"
#include "timeline/PhTimelineOwner.hpp"
#include <animation/PhAnimationValueAdapter.hpp>
#include <animation/PhTimeline.hpp>
#include <command/component/PhAddComponentCommand.hpp>
#include <command/node/PhInsertNodeCommand.hpp>
#include <core/PhGradient.hpp>
#include <core/PhLog.hpp>
#include <core/PhVectorPath.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <scene/PhScene.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneCompositeArchive.hpp>
#include <scene/composite/PhShapeLayers.hpp>
#include <scene/composite/components/PhBlurLayerComponent.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhGlowLayerComponent.hpp>
#include <scene/composite/components/PhGroupLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeModifierLayerComponents.hpp>
#include <scene/composite/components/PhShapePartLayerComponents.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <iterator>
#include <memory>
#include <numbers>
#include <optional>
#include <utility>

namespace PhMorphMotions {

namespace {

using Fill = Shape::Fill;
using Numbers = std::vector<double>;
using PhMorphPieces::isClosed;
using PhMorphPieces::Piece;
using PhMorphPieces::Placing;
namespace Transforms = PhVectorTransforms;

constexpr double kSeconds = 0.8;
constexpr double kKeyEpsilon = 1e-6;
// More than these are no picture anybody draws, and each gets tracks.
constexpr size_t kMostPieces = 300;

// ── Layers ───────────────────────────────────────────────────────────────────

const PhLayer *canvasOf(const PhLayer &layer) {
  const PhLayer *top = &layer;
  for (const PhLayer *above = layer.parent(); above; above = above->parent()) {
    top = above;
    if (above->getComponent<PhCanvasLayerComponent>())
      break;
  }
  return top;
}

size_t placeOf(const PhLayer &layer) {
  const PhLayer *parent = layer.parent();
  for (size_t i = 0; parent && i < parent->childCount(); ++i)
    if (parent->childNode(i) == &layer)
      return i;
  return 0;
}

// An animation clip finds a layer by its name.
std::string freeName(const PhLayer &parent, const std::string &name) {
  const auto isTaken = [&](const std::string &candidate) {
    return std::ranges::any_of(parent.children(), [&](const PhLayer *child) {
      return child->name() == candidate;
    });
  };
  if (!isTaken(name))
    return name;
  for (int i = 1;; ++i)
    if (std::string candidate = std::format("{} ({})", name, i);
        !isTaken(candidate))
      return candidate;
}

void makePath(Shape &shape, const PhVectorShape2d &outline) {
  shape.setVectorShape(outline);
  shape.setKind(Shape::Kind::Path);
}

// All its points in the middle of it, where there is nothing to be seen of it.
PhVectorShape2d gatheredIn(const PhVectorShape2d &shape) {
  PhVectorShape2d made = shape;
  PhVector2f middle(0.0f, 0.0f);
  if (const auto bounds = shape.path().bounds(Transforms::kIdentity))
    middle = (bounds->least + bounds->most) * 0.5f;
  std::vector<PhSplineKnot2f> knots = made.knots();
  for (PhSplineKnot2f &knot : knots) {
    knot.position = middle;
    knot.inTangent = knot.outTangent = PhVector2f(0.0f, 0.0f);
  }
  made.setKnots(std::move(knots));
  return made;
}

// What is saved of something is as it is without the motion that is shown.
void takeShown(PhObject &to, const PhObject &from) {
  for (const PhPropertyInfo &each : from.typeInfo()->properties())
    if (!each.isReadOnly())
      to.setProperty(each.name(), from.getProperty(each.name()));
}

// One that looks like it now, for its shape and how that is drawn, on no layer
// yet, without what is under it and what else it has or does.
std::unique_ptr<PhLayer> copied(const PhLayer &layer, bool withModifiers) {
  auto made = PhSceneCompositeArchive::instantiateLayer(
      PhSceneCompositeArchive::saveLayer(layer));
  if (!made)
    return nullptr;
  for (PhLayer *child : made->children())
    made->takeChildNode(child);
  const auto isKept = [&](PhLayerComponent *component) {
    if (const auto *modifier =
            dynamic_cast<PhShapeModifierLayerComponent *>(component))
      return withModifiers || modifier->isRepeating();
    if (const auto *group = dynamic_cast<PhGroupLayerComponent *>(component))
      return !group->matte().get();
    return dynamic_cast<Shape *>(component) ||
           dynamic_cast<PhShapePartLayerComponent *>(component) ||
           dynamic_cast<PhRendererLayerComponent *>(component) ||
           dynamic_cast<PhBlurLayerComponent *>(component) ||
           dynamic_cast<PhGlowLayerComponent *>(component);
  };
  auto shown = layer.allComponents();
  for (PhLayerComponent *component : made->allComponents()) {
    const auto its = std::ranges::find_if(shown, [&](const auto *each) {
      return each && each->typeInfo() == component->typeInfo();
    });
    if (isKept(component) && its != shown.end())
      takeShown(*component, **its);
    if (its != shown.end())
      *its = nullptr;
    if (!isKept(component))
      made->removeComponent(component);
  }
  for (const char *path :
       {"position", "size", "scale", "rotation", "pivot", "opacity"})
    made->setProperty(path, layer.getProperty(path));
  return made->getComponent<Shape>() ? std::move(made) : nullptr;
}

// How much of it the groups it is in leave to be seen, up to `whole`, which is
// not one of them; or all of them.
double opacityOver(const PhLayer &layer, const PhLayer *whole = nullptr) {
  double opacity = 1.0;
  for (const PhLayer *above = layer.parent();
       above && above != whole &&
       !above->getComponent<PhCanvasLayerComponent>();
       above = above->parent())
    if (above->isDrawnAsOne())
      opacity *= above->opacity();
  return opacity;
}

// As a whole: that of a layer reaches what is under it where that is one
// picture with it, and else only what it draws itself.
double opacityAsWhole(const PhLayer &layer) {
  return layer.isDrawnAsOne() || PhMorphPieces::isPicture(layer)
             ? layer.opacity()
             : 1.0;
}
// Of a piece, but for what it has from `whole`.
double opacityOf(const Piece &piece, const PhLayer *whole) {
  if (!piece.picture)
    return piece.layer->opacity() * opacityOver(*piece.layer, whole);
  // The topmost there has that of the picture itself.
  const PhLayer *top = piece.layer;
  while (top->parent())
    top = top->parent();
  double opacity = piece.layer->opacity() * opacityOver(*piece.layer, top);
  if (piece.picture != whole)
    opacity *= piece.picture->opacity() * opacityOver(*piece.picture, whole);
  return opacity;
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
  std::vector<std::unique_ptr<PhCommand>> &added; // and there already
  bool isOnlyShown;
  std::vector<const PhLayer *> merged; // have a Merge for their holes
  // The groups all of it is in and goes to, where it is more than a shape.
  PhLayer *whole = nullptr;
  PhLayer *otherWhole = nullptr;

  // How a property is at that time.
  PhVariant now(PhObject &object, const char *path) const {
    return at(time, object, path);
  }
  PhVariant at(double when, PhObject &object, const char *path) const {
    int track = -1;
    // Looking for it makes one where there is none.
    std::optional<PhTimeline> looked;
    if (PhTimelineOwner::isTimeline(owner))
      track = PhTimelineOwner::trackOf(timeline, object, path);
    else
      track = PhTimelineOwner::trackFor(looked.emplace(timeline), owner, object,
                                        path);
    if (track >= 0 && track < std::ssize(timeline.tracks()))
      if (auto value = PhMotionSteps::valueAt(timeline, track, path, when))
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
    const auto has = [&](const PhTimeline &in, int track) {
      return track >= 0 && track < std::ssize(in.tracks()) &&
             in.tracks()[static_cast<size_t>(track)].keys(path);
    };
    if (PhTimelineOwner::isTimeline(owner))
      return has(timeline, PhTimelineOwner::trackOf(timeline, object, path));
    PhTimeline looked = timeline;
    const int track = PhTimelineOwner::trackFor(looked, owner, object, path);
    return has(looked, track);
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
    PhTimelineTrack &lane = timeline.track(static_cast<size_t>(track));
    PhTimelineClip &clip = lane.clipToKeyAt(time);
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
    const std::vector<PhAnimationChannel> was = property.channels();
    for (size_t c = 0; c < first.size(); ++c) {
      PhAnimationChannel &channel = property.channel(c);
      std::vector<PhKeyframe> keys = channel.keys();
      const auto leadsOn = [](const PhKeyframe &key) {
        return key.interp == PhKeyInterp::Eased ||
               key.interp == PhKeyInterp::Handles;
      };
      // One that is under way goes no further than here.
      auto cut = PhKeyCuts::before(was[c], begin, [&](double at) {
        return adapter.keysOf(adapter.numbersOf(adapter.sample(was, at)), at,
                              PhKeyInterp::Handles)[c];
      });
      double until = end;
      for (size_t i = 1; i < keys.size(); ++i)
        if (leadsOn(keys[i - 1]) && keys[i - 1].time < begin - kKeyEpsilon &&
            keys[i].time > begin + kKeyEpsilon)
          until = std::max(until, keys[i].time);
      std::erase_if(keys, [&](const PhKeyframe &key) {
        return key.time < until + kKeyEpsilon;
      });
      keys.insert(keys.begin(), std::make_move_iterator(cut.keys.begin()),
                  std::make_move_iterator(cut.keys.end()));
      channel.setKeys(std::move(keys));
      first[c].inTangent = cut.inTangent;
      first[c].ease.easing = PhTweenEasing::EaseInOutCubic;
      channel.insertKey(first[c]);
      channel.insertKey(last[c]);
    }
    const auto index = static_cast<int>(&clip - lane.clips.data());
    placed.push_back({track, index, path, begin});
    placed.push_back({track, index, path, end});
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

  // ── Layers that come to be there ───────────────────────────────────────────

  PhLayer *insert(PhLayer &parent, std::unique_ptr<PhLayer> layer,
                  size_t index = SIZE_MAX) {
    layer->setName(freeName(parent, layer->name()));
    auto step = std::make_unique<PhInsertNodeCommand>(&parent, std::move(layer),
                                                      "Add Layer", index);
    step->execute();
    auto *there = static_cast<PhLayer *>(step->insertedNode());
    added.push_back(std::move(step));
    return there;
  }

  bool canHaveHoles(const PhLayer &layer) const {
    if (std::ranges::find(merged, &layer) != merged.end())
      return true;
    return layer.getEnabledComponent<PhShapeMergeLayerComponent>()
               ? PhMorphPieces::holesOf(layer).has_value()
               : !PhMorphPieces::hasShapeUnder(layer);
  }
  // Has a layer take away what is under it. It has one Merge at most.
  void mergeHoles(PhLayer &layer) {
    using Merge = PhShapeMergeLayerComponent;
    if (std::ranges::find(merged, &layer) != merged.end())
      return;
    merged.push_back(&layer);
    if (auto *there = layer.getComponent<Merge>()) {
      const Merge usual; // which subtracts
      for (const char *path : {"operation", "showParts"})
        set(*there, path, usual.getProperty(path));
      set(*there, "enabled", PhVariant(true));
      return;
    }
    auto step = std::make_unique<PhAddComponentCommand>(
        &layer, std::make_shared<Merge>());
    step->execute();
    added.push_back(std::move(step));
  }
  static std::unique_ptr<PhLayer> holeIn(const PhLayer &layer,
                                         const PhVectorShape2d &outline) {
    auto hole = std::make_unique<PhLayer>("Hole");
    hole->setSize(layer.size());
    hole->setPivot(layer.pivot());
    hole->addComponent(std::make_shared<PhRendererLayerComponent>());
    auto shape = std::make_shared<Shape>();
    makePath(*shape, outline);
    shape->setFill(Fill::Solid);
    shape->setLineWidth(0.0f);
    hole->addComponent(std::move(shape));
    return hole;
  }
  PhLayer *makeHole(PhLayer &under, const PhVectorShape2d &outline) {
    mergeHoles(under);
    return insert(under, holeIn(under, outline));
  }

  // Has a layer be there, or be no longer, from then on; or a component of one,
  // where it is that and the path "enabled".
  void switchAt(PhObject &what, double when, bool on,
                const char *path = "active") {
    const int track = PhTimelineOwner::trackFor(timeline, owner, what, path);
    if (track < 0)
      return;
    PhTimelineClip &clip =
        timeline.track(static_cast<size_t>(track)).clipToKeyAt(when);
    const double at = std::max(0.0, clip.localTime(when));
    clip.reachTo(at);
    PhAnimationTrack &property = clip.animation.track(path, "bool");
    property.ensureChannels(1);
    PhAnimationChannel &channel = property.channel(0);
    std::vector<PhKeyframe> keys = channel.keys();
    const bool isNew = keys.empty();
    // What a morph before this one was to do in the meantime.
    const double until = clip.localTime(when + kSeconds);
    std::erase_if(keys, [&](const PhKeyframe &key) {
      return key.time > at - kKeyEpsilon && key.time < until + kKeyEpsilon;
    });
    channel.setKeys(std::move(keys));
    if (isNew && at > clip.from + kKeyEpsilon)
      channel.insertKey({clip.from, on ? 0.0 : 1.0, PhKeyInterp::Constant});
    channel.insertKey({at, on ? 1.0 : 0.0, PhKeyInterp::Constant});
  }
  // A morph that this one takes over may have it gone by and by.
  void keepOn(PhLayer &layer) {
    if (isKeyed(layer, "active"))
      switchAt(layer, time, true);
  }

  // ── One piece ──────────────────────────────────────────────────────────────

  // What there is of a piece in the scene.
  struct Slot {
    PhLayer *layer = nullptr;
    Shape *shape = nullptr;
    const Piece *piece = nullptr;
    std::vector<PhLayer *> holes; // as the piece's
  };

  Slot copyOf(const Slot &slot, PhLayer &parent, size_t index) {
    const Piece &piece = *slot.piece;
    auto made = copied(*slot.layer, !piece.isMade);
    if (!made)
      return {};
    if (piece.isMade)
      makePath(*made->getComponent<Shape>(), piece.outline);
    PhLayer *layer = insert(parent, std::move(made), index);
    Slot copy{layer, layer->getComponent<Shape>(), &piece, {}};
    for (size_t i = 0; i < piece.holes.size(); ++i)
      if (piece.isMade)
        copy.holes.push_back(makeHole(*layer, piece.holes[i]));
      else if (auto hole = copied(*slot.holes[i], true))
        copy.holes.push_back(insert(*layer, std::move(hole)));
    if (copy.holes.size() != piece.holes.size())
      copy.holes.clear();
    return copy;
  }

  // Of the pieces of one layer, which has the first of them itself.
  std::vector<Slot> piecesIn(PhLayer &layer, std::span<const Piece> pieces) {
    std::vector<Slot> places;
    const Piece &first = pieces.front();
    places.push_back({&layer, first.shape, &first, first.holeLayers});
    if (!first.isMade)
      return places;
    PhLayer &parent = *layer.parent();
    for (const Piece &piece : pieces.subspan(1)) {
      Slot from{&layer, piece.shape, &piece, {}};
      if (Slot copy = copyOf(from, parent, placeOf(*places.back().layer) + 1);
          copy.layer)
        places.push_back(std::move(copy));
    }
    // From now on it is what they made of it.
    Shape path;
    makePath(path, first.outline);
    for (const char *each : {"vectorShape", "shape"})
      set(*first.shape, each, path.getProperty(each));
    for (PhLayerComponent *component : layer.allComponents())
      if (const auto *modifier =
              dynamic_cast<PhShapeModifierLayerComponent *>(component);
          modifier && modifier->isEnabled() && !modifier->isRepeating())
        set(*component, "enabled", PhVariant(false));
    if (const auto *merge =
            layer.getEnabledComponent<PhShapeMergeLayerComponent>();
        merge && !merge->showsParts()) {
      hideShapesUnder(layer);
      mergeHoles(layer);
    }
    for (const PhVectorShape2d &hole : first.holes)
      places.front().holes.push_back(makeHole(layer, hole));
    return places;
  }
  void hideShapesUnder(const PhLayer &layer) {
    for (PhLayer *child : layer.children())
      if (!child->isActive() || child->getComponent<PhCanvasLayerComponent>())
        continue;
      else if (child->getEnabledComponent<Shape>())
        set(*child, "active", PhVariant(false));
      else
        hideShapesUnder(*child);
  }

  // How a layer is to be to look as a piece does.
  struct Going {
    Placing own, goes;
    PhVectorShape2d outline;
    std::vector<PhVectorShape2d> holes;
    double opacity = 1.0;
    double larger = 1.0; // a pixel of the other's layer than one of its own
    bool canMove = false;
  };
  std::optional<Going> goingTo(PhLayer &layer, const Piece &goal) const {
    Going going;
    going.own = going.goes = placingOf(layer);
    const PhVectorTransform there =
        goal.picture ? Transforms::joined(PhMorphPieces::worldOf(*goal.layer),
                                          PhMorphPieces::worldOf(*goal.picture))
                     : PhMorphPieces::worldOf(*goal.layer);
    const PhVectorTransform above =
        layer.parent() ? PhMorphPieces::worldOf(*layer.parent())
                       : Transforms::kIdentity;
    const auto back = Transforms::inverted(above);
    if (!back)
      return std::nullopt;
    const PhVectorTransform target =
        Transforms::joined(PhMorphPieces::placesOf(goal), *back);
    going.canMove = !layer.isPlaced() && !layer.isPropertyLocked("position") &&
                    !layer.isPropertyLocked("size") &&
                    !layer.isPropertyLocked("rotation");
    if (going.canMove)
      going.goes = placedLike(going.own, target).value_or(going.own);
    // What the layer does not do its path does.
    const auto rest = Transforms::inverted(going.goes.transform());
    if (!rest)
      return std::nullopt;
    const PhVectorTransform left = Transforms::joined(target, *rest);
    const bool isLeft = !isSame(
        Numbers(left.begin(), left.end()),
        Numbers(Transforms::kIdentity.begin(), Transforms::kIdentity.end()));
    going.outline = isLeft ? goal.outline.moved(left) : goal.outline;
    for (const PhVectorShape2d &hole : goal.holes)
      going.holes.push_back(isLeft ? hole.moved(left) : hole);
    // What it is in as a whole is seen as that is: see keyWhole().
    const double over = whole ? 1.0 : opacityOver(layer);
    going.opacity =
        std::min(1.0, opacityOf(goal, otherWhole) / std::max(over, 1e-6));
    const float scale =
        std::sqrt(std::abs(going.own.scale.x() * going.own.scale.y()) *
                  std::abs(above[0] * above[3] - above[1] * above[2]));
    if (scale > 1e-6f)
      going.larger = Transforms::scaleOf(there) / scale;
    return going;
  }

  // The path it has by then.
  PhVectorShape2d pathOf(Shape &shape) const {
    if (isKeyed(shape, "vectorShape"))
      if (const auto is = now(shape, "vectorShape").getAs<PhVectorShape2d>())
        return *is;
    return shape.asPath();
  }

  // Those in it go along with it, so that it is one thing that changes.
  void keyHoles(const Slot &slot, const Going &going) {
    const std::vector<int> places =
        PhMorphPieces::pairedHoles(slot.piece->holes, going.holes);
    const auto ratio = [](float to, float from) {
      return std::abs(from) > 1e-6f ? to / from : 1.0f;
    };
    const PhVector2f larger(ratio(going.goes.size.x(), going.own.size.x()),
                            ratio(going.goes.size.y(), going.own.size.y()));
    std::vector<bool> isThere(going.holes.size(), false);
    for (size_t i = 0; i < slot.holes.size(); ++i) {
      PhLayer &layer = *slot.holes[i];
      Shape &shape = *layer.getComponent<Shape>();
      const Placing is = placingOf(layer);
      Placing goes = is;
      goes.position = is.position.cwiseProduct(larger);
      goes.size = is.size.cwiseProduct(larger);
      const PhVectorShape2d from = pathOf(shape);
      std::pair ends{from, gatheredIn(from)};
      const auto back = Transforms::inverted(goes.transform());
      if (const int place = places[i]; place >= 0 && back) {
        const auto index = static_cast<size_t>(place);
        isThere[index] = true;
        ends = PhVectorShape2d::matched(
            from, going.holes[index].moved(
                      Transforms::joined(going.goes.rect(), *back)));
      }
      if (!keyPath(shape, layer, ends))
        return;
      key(layer, "position", "Vector2f", numbersOf(is.position),
          numbersOf(goes.position));
      key(layer, "size", "Vector2f", numbersOf(is.size), numbersOf(goes.size));
    }
    for (size_t i = 0; i < going.holes.size(); ++i) {
      if (isThere[i])
        continue;
      if (!canHaveHoles(*slot.layer)) {
        PH_LOG_WARN("{}: it gets no holes, as there are other shapes under it",
                    slot.layer->name());
        return;
      }
      const PhVectorShape2d &to = going.holes[i];
      const PhVectorShape2d from = gatheredIn(to);
      PhLayer *hole = makeHole(*slot.layer, from);
      if (!keyPath(*hole->getComponent<Shape>(), *hole, {from, to}))
        return;
      key(*hole, "size", "Vector2f", numbersOf(going.own.size),
          numbersOf(going.goes.size));
    }
  }

  // Whether what is under it is seen through it: a copy that lies on it is seen
  // too then.
  static bool isSeenThrough(const Shape &shape) {
    if (shape.layer()->opacity() < 1.0f || shape.fillOpacity() < 1.0f ||
        shape.fill() == Fill::None)
      return true;
    if (!shape.hasGradient())
      return shape.fillColor().a < 1.0f;
    const PhGradient gradient = shape.fillGradient();
    return std::ranges::any_of(
        gradient.stops(), [](const auto &stop) { return stop.color.a < 1.0f; });
  }

  void turn(const Slot &slot, const Piece &goal, bool isCopy, bool stays) {
    PhLayer &layer = *slot.layer;
    Shape &shape = *slot.shape;
    const auto going = goingTo(layer, goal);
    if (!going ||
        !keyPath(shape, layer,
                 PhVectorShape2d::matched(
                     slot.piece->isMade ? slot.piece->outline : pathOf(shape),
                     going->outline))) {
      if (isCopy)
        layer.setActive(false);
      return;
    }
    if (going->canMove) {
      key(layer, "position", "Vector2f", numbersOf(going->own.position),
          numbersOf(going->goes.position));
      key(layer, "size", "Vector2f", numbersOf(going->own.size),
          numbersOf(going->goes.size));
      key(layer, "rotation", "float", {going->own.rotation},
          {going->goes.rotation});
    }
    key(layer, "opacity", "float",
        isCopy && isSeenThrough(shape) ? Numbers{0.0}
                                       : now(layer, "opacity", "float"),
        {stays || !isSeenThrough(*goal.shape) ? going->opacity : 0.0});
    keyFill(shape, *goal.shape);
    keyLine(shape, *goal.shape, going->larger);
    keyHoles(slot, *going);
    if (isCopy)
      comes(layer);
    else
      keepOn(layer);
    if (!stays)
      switchAt(layer, time + kSeconds, false);
  }

  // From the time on; in a scene that only shows it, not at all without it.
  void comes(PhLayer &layer) {
    switchAt(layer, time, true);
    if (isOnlyShown)
      layer.setActive(false);
  }

  // The goal itself, where nothing can turn into it.
  void appear(const Piece &goal, PhLayer &parent, size_t index) {
    auto made = copied(*goal.layer, false);
    if (!made)
      return;
    PhLayer &layer = *insert(parent, std::move(made), index);
    const auto going = goingTo(layer, goal);
    if (!going) {
      layer.setActive(false);
      return;
    }
    layer.setPosition(going->goes.position);
    layer.setSize(going->goes.size);
    layer.setRotation(static_cast<float>(going->goes.rotation));
    layer.setOpacity(static_cast<float>(going->opacity));
    Shape &shape = *layer.getComponent<Shape>();
    makePath(shape, going->outline);
    shape.setLineWidth(static_cast<float>(shape.lineWidth() * going->larger));
    for (const PhVectorShape2d &hole : going->holes)
      makeHole(layer, hole);
    key(layer, "opacity", "float", {0.0}, {going->opacity});
    comes(layer);
  }

  // ── All of it ──────────────────────────────────────────────────────────────

  // A group is seen through as a whole, with what is in it not seen through one
  // another. Those in it are not seen through any more.
  void keyWhole(std::span<const Slot> places) {
    double to = 1.0;
    if (otherWhole)
      to = opacityOver(*otherWhole) * opacityAsWhole(*otherWhole);
    to = std::min(1.0, to / std::max(opacityOver(*whole), 1e-6));
    if (whole->isDrawnAsOne()) {
      key(*whole, "opacity", "float", now(*whole, "opacity", "float"), {to});
    } else if (to < 1.0) {
      auto step = std::make_unique<PhAddComponentCommand>(
          whole, std::make_shared<PhGroupLayerComponent>());
      step->execute();
      added.push_back(std::move(step));
      set(*whole, "opacity", PhVariant(1.0f));
      key(*whole, "opacity", "float", {1.0}, {to});
    }
    std::vector<const PhLayer *> done;
    for (const Slot &slot : places)
      for (PhLayer *above = slot.layer->parent(); above && above != whole;
           above = above->parent())
        if (above->isDrawnAsOne() &&
            std::ranges::find(done, above) == done.end()) {
          done.push_back(above);
          key(*above, "opacity", "float", now(*above, "opacity", "float"),
              {1.0});
        }
  }

  // What a single shape is, to go under its layer: each of its pieces by
  // itself, for all that becomes of them to be there too.
  static std::unique_ptr<PhLayer> piecesOf(PhLayer &layer) {
    auto all = PhMorphPieces::standInFor(layer);
    for (const Piece &piece : PhMorphPieces::piecesOf(layer)) {
      auto made = copied(layer, !piece.isMade);
      if (!made)
        return nullptr;
      // What is of the layer as a whole stays with that.
      for (PhLayerComponent *component : made->allComponents())
        if (component->drawsAsOne())
          made->removeComponent(component);
      made->getComponent<PhRendererLayerComponent>()->setBlendMode(
          PhBlendMode2d::Normal);
      made->setPosition({0.0f, 0.0f});
      made->setRotation(0.0f);
      made->setScale({1.0f, 1.0f});
      made->setOpacity(1.0f);
      if (piece.isMade) {
        makePath(*made->getComponent<Shape>(), piece.outline);
        for (const PhVectorShape2d &hole : piece.holes)
          made->addChild(holeIn(*made, hole));
        if (!piece.holes.empty())
          made->addComponent(std::make_shared<PhShapeMergeLayerComponent>());
      } else {
        for (const PhLayer *each : piece.holeLayers)
          if (auto hole = copied(*each, true)) {
            hole->setName(freeName(*made, hole->name()));
            made->addChild(std::move(hole));
          }
      }
      made->setName(freeName(*all, made->name()));
      all->addChild(std::move(made));
    }
    return all;
  }

  // Has a component be off from then on.
  void switchOff(PhLayerComponent &component) {
    switchAt(component, time, false, "enabled");
    if (!isOnlyShown)
      set(component, "enabled", PhVariant(false));
  }
  // Those that a Merge had, which nothing takes any longer.
  void switchOffParts(const PhLayer &layer) {
    for (PhLayer *child : layer.children()) {
      if (!child->isActive() || child->getComponent<PhCanvasLayerComponent>())
        continue;
      if (!PhShapeMergeLayerComponent::takes(*child)) {
        switchOffParts(*child);
        continue;
      }
      switchAt(*child, time, false);
      if (!isOnlyShown)
        set(*child, "active", PhVariant(false));
    }
  }
  // Ends a motion that would take along what goes somewhere by itself.
  void hold(PhObject &object, const char *path, const char *typeName) {
    const Numbers is = now(object, path, typeName);
    const auto isElsewhere = [&](double after) {
      return !isSame(
          is, adapterOf(typeName).numbersOf(at(time + after, object, path)));
    };
    if (isElsewhere(kSeconds * 0.5) || isElsewhere(kSeconds))
      key(object, path, typeName, is, is);
  }

  // From then on shapes are there in place of what a layer draws until then.
  void replace(PhLayer &layer, std::unique_ptr<PhLayer> shapes) {
    for (const char *path : {"position", "scale"})
      hold(layer, path, "Vector2f");
    hold(layer, "rotation", "float");
    if (layer.isDrawnAsOne())
      hold(layer, "opacity", "float");
    keepOn(layer);
    auto *shape = layer.getEnabledComponent<Shape>();
    if (const auto *merge =
            layer.getEnabledComponent<PhShapeMergeLayerComponent>();
        shape && merge && !merge->showsParts())
      switchOffParts(layer);
    PhLayer &all = *insert(layer, std::move(shapes), 0);
    comes(all);
    switchOff(*layer.getEnabledComponent<PhRendererLayerComponent>());
    if (shape)
      switchOff(*shape);
    if (!whole || whole == &layer)
      whole = &all;
  }

  // The shapes of one object into those of another.
  void turn(std::span<PhLayer *const> layers, std::span<const Piece> goals) {
    std::vector<std::vector<Piece>> own;
    size_t count = 0;
    const auto take = [&](PhLayer &layer) {
      if (auto pieces = PhMorphPieces::piecesOf(layer); !pieces.empty()) {
        count += pieces.size();
        own.push_back(std::move(pieces));
      }
    };
    // A single shape that becomes several is no more one than a picture is.
    const bool isSplit =
        !whole && goals.size() > 1 &&
        layers.front()->getEnabledComponent<PhRendererLayerComponent>();
    std::vector<std::pair<PhLayer *, std::unique_ptr<PhLayer>>> replaced;
    for (PhLayer *layer : layers) {
      if (!layer->parent())
        continue;
      const bool isPicture = PhMorphPieces::isPicture(*layer);
      if (!isPicture && !isSplit) {
        take(*layer);
      } else if (auto shapes = isPicture ? PhMorphPieces::shapesOf(*layer)
                                         : piecesOf(*layer)) {
        for (PhLayer *each : PhMorphPieces::layersOf(*shapes))
          take(*each);
        replaced.emplace_back(layer, std::move(shapes));
      }
    }
    if (own.empty() || goals.empty())
      return;
    if (std::max(count, goals.size()) > kMostPieces) {
      PH_LOG_WARN("{}: there would be {} shapes to turn into others, and no "
                  "more than {} are",
                  layers.front()->name(), std::max(count, goals.size()),
                  kMostPieces);
      return;
    }
    for (auto &[layer, shapes] : replaced)
      replace(*layer, std::move(shapes));
    if (!whole)
      otherWhole = nullptr;
    std::vector<Slot> places;
    std::vector<Piece> pieces;
    for (const auto &each : own)
      for (Slot &slot : piecesIn(*each.front().layer, each)) {
        pieces.push_back(*slot.piece);
        places.push_back(std::move(slot));
      }

    if (whole)
      keyWhole(places);

    const auto pairs = PhMorphPieces::paired(pieces, goals);
    for (size_t i = 0; i < pairs.size();) {
      const Slot &slot = places[pairs[i].from];
      size_t end = i, first = i;
      for (; end < pairs.size() && pairs[end].from == pairs[i].from; ++end)
        if (pairs[end].isFirst)
          first = end;
      // The copies lie as what they turn into does, before it and after it.
      PhLayer *last = slot.layer;
      PhLayer &parent = *slot.layer->parent();
      for (; i < end; ++i) {
        const Piece &goal = goals[pairs[i].to];
        const size_t index =
            i < first ? placeOf(*slot.layer) : placeOf(*last) + 1;
        const size_t before = added.size();
        if (slot.piece->outline.closed() != goal.outline.closed()) {
          if (i == first) {
            key(*slot.layer, "opacity", "float",
                now(*slot.layer, "opacity", "float"), {0.0});
            keepOn(*slot.layer);
          }
          if (pairs[i].stays)
            appear(goal, parent, index);
        } else if (i == first) {
          turn(slot, goal, false, pairs[i].stays);
          continue;
        } else if (const Slot copy = copyOf(slot, parent, index); copy.layer) {
          turn(copy, goal, true, true);
        }
        if (i >= first && added.size() > before)
          last = static_cast<PhLayer *>(parent.childNode(index));
      }
    }
  }

  // A plain one, where the shape is and as large.
  void turn(PhLayer &layer, const Plain &plain) {
    Shape &shape = *layer.getEnabledComponent<Shape>();
    if (!isClosed(shape))
      return;
    const PhVectorShape2d from = pathOf(shape);
    Shape made;
    made.setKind(plain.kind);
    if (plain.points > 0)
      made.setPoints(plain.points);
    const auto bounds = from.path().bounds(Transforms::kIdentity);
    PhVectorTransform fits = Transforms::kIdentity;
    if (bounds) {
      const PhVector2f size = bounds->most - bounds->least;
      if (size.x() > 1e-6f && size.y() > 1e-6f)
        fits = {size.x(),         0.0f, 0.0f, size.y(), bounds->least.x(),
                bounds->least.y()};
    }
    PhVectorShape2d to = from;
    to.setOutline(made.asPath().moved(fits).outline());
    if (!keyPath(shape, layer, PhVectorShape2d::matched(from, to)))
      return;
    keepOn(layer);
    // It has none.
    const std::vector<Piece> own = PhMorphPieces::piecesOf(layer);
    if (own.size() == 1 && !own.front().isMade) {
      Going going;
      going.own = going.goes = placingOf(layer);
      keyHoles({&layer, &shape, &own.front(), own.front().holeLayers}, going);
    }
  }

  bool keyPath(Shape &shape, const PhLayer &layer,
               const std::pair<PhVectorShape2d, PhVectorShape2d> &ends) {
    const size_t had = settings.size();
    if (!key(shape, "vectorShape", "VectorShape2d", numbersOf(ends.first),
             numbersOf(ends.second))) {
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
            PhVariant(std::make_shared<PhVectorShape2d>(ends.first)));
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

PhLayer *layerOf(PhObject &object) {
  return dynamic_cast<PhLayer *>(PhTimelineOwner::nodeOf(&object));
}
bool isUnder(const PhLayer &layer, const PhLayer &above) {
  for (const PhLayer *each = layer.parent(); each; each = each->parent())
    if (each == &above)
      return true;
  return false;
}
// Whether one can turn into the other, not being a part of it: a shape can turn
// into one it is on or that is on it.
bool areApart(const PhLayer &one, const PhLayer &other) {
  const auto isGroup = [](const PhLayer &layer) {
    return !layer.getEnabledComponent<Shape>();
  };
  return &one != &other && !(isGroup(one) && isUnder(other, one)) &&
         !(isGroup(other) && isUnder(one, other));
}

// What there is of a layer that is one and has others in it, or null.
PhLayer *wholeOf(PhLayer *layer) {
  if (!layer || layer->getEnabledComponent<Shape>())
    return nullptr;
  if (PhLayer *others = PhMorphPieces::standInOf(*layer))
    return others;
  if (!PhShapeLayers::pictureOn(*layer) || PhMorphPieces::isPicture(*layer))
    return layer;
  // Where it was a picture its shapes are in one of their own, whose opacity
  // was not of the picture as well.
  PhLayer *only = nullptr;
  for (PhLayer *child : layer->children())
    if (child->isActive() && !PhMorphPieces::layersOf(*child).empty()) {
      if (only || child->getEnabledComponent<Shape>())
        return layer;
      only = child;
    }
  return only ? only : layer;
}

// Whether there are closed ones in it, and lines.
struct Sorts {
  bool closed = false, open = false;
  size_t count = 0; // of layers, a picture being one
  bool meets(const Sorts &other) const {
    return (closed && other.closed) || (open && other.open);
  }
};
Sorts sortsOf(PhLayer &layer) {
  Sorts sorts;
  for (const PhLayer *each : PhMorphPieces::layersOf(layer)) {
    ++sorts.count;
    if (PhMorphPieces::isPicture(*each)) {
      const auto own = PhMorphPieces::sortsOf(*each);
      sorts.closed = sorts.closed || own.closed;
      sorts.open = sorts.open || own.open;
      continue;
    }
    (isClosed(*each->getEnabledComponent<Shape>()) ? sorts.closed
                                                   : sorts.open) = true;
  }
  return sorts;
}

// What goes with the layers that are hidden, and is nowhere in what turned into
// them.
void tellOfTheRest(const PhLayer &group) {
  size_t others = 0, pictures = 0;
  const auto look = [&](const auto &self, const PhLayer &layer) -> void {
    if (!layer.isActive())
      return;
    others += layer.getEnabledComponent<PhRendererLayerComponent>() &&
              !layer.getEnabledComponent<Shape>() &&
              !PhMorphPieces::isPicture(layer);
    const auto *drawn = layer.getEnabledComponent<PhGroupLayerComponent>();
    pictures += (drawn && drawn->matteLayer()) ||
                layer.getEnabledComponent<PhBlurLayerComponent>() ||
                layer.getEnabledComponent<PhGlowLayerComponent>();
    for (const PhLayer *child : layer.children())
      self(self, *child);
  };
  for (const PhLayer *child : group.children())
    look(look, *child);
  if (others > 0)
    PH_LOG_WARN("{}: {} of the layers in it are no Shapes, texts or SVGs, and "
                "nothing turns into them. A Lottie animation can be converted "
                "to shapes first",
                group.name(), others);
  if (pictures > 0)
    PH_LOG_WARN("{}: what turns into it does not get its mattes, blurs and "
                "glows",
                group.name());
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
  auto *layer = layerOf(object);
  return layer ? layer->getEnabledComponent<Shape>() : nullptr;
}

std::vector<Other> othersFor(PhScene &scene,
                             const std::vector<std::string> &objectIds) {
  std::vector<Other> others;
  std::vector<std::pair<PhLayer *, Sorts>> own;
  for (const std::string &id : objectIds)
    if (PhObject *object = scene.findObjectById(id))
      if (PhLayer *layer = layerOf(*object);
          layer && !layer->getComponent<PhCanvasLayerComponent>())
        if (const Sorts sorts = sortsOf(*layer); sorts.closed || sorts.open)
          own.emplace_back(layer, sorts);
  if (own.empty())
    return others;
  const auto collect = [&](const auto &self, const PhLayer &under) -> void {
    for (PhLayer *layer : under.children()) {
      const bool isOwn = std::ranges::any_of(
          own, [&](const auto &each) { return each.first == layer; });
      if (!isOwn && !layer->getComponent<PhCanvasLayerComponent>() &&
          !PhShapeMergeLayerComponent::takes(*layer)) {
        const Sorts sorts = sortsOf(*layer);
        const bool isGroup = !layer->getEnabledComponent<Shape>() &&
                             !PhMorphPieces::isPicture(*layer);
        // One around a single shape is no other than that.
        if ((!isGroup || sorts.count > 1) &&
            std::ranges::any_of(own, [&](const auto &each) {
              return areApart(*each.first, *layer) && each.second.meets(sorts);
            }))
          others.push_back({layer->id(), layer->name(), isGroup});
      }
      self(self, *layer);
    }
  };
  collect(collect, *canvasOf(*own.front().first));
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
  PhLayer *other = object ? layerOf(*object) : nullptr;
  if (!owner || (!shape && !other))
    return result;
  PhMorphPieces::Drawn goals;
  if (other)
    goals = PhMorphPieces::asDrawnIn(*other);
  std::vector<PhScenePropertyEdit> settings;
  std::vector<std::unique_ptr<PhCommand>> added;
  auto edits = PhTimelineOwner::edited(
      scene, owner, [&](PhScene &, PhTimeline &timeline) {
        Morph morph{timeline,
                    owner,
                    std::max(time, 0.0),
                    result.keys,
                    settings,
                    added,
                    PhTimelineOwner::canPreview(owner)};
        std::vector<PhLayer *> done;
        bool isAbove = false; // one of them is in the other
        for (const std::string &id : objectIds) {
          PhObject *each = scene.findObjectById(id);
          PhLayer *own = each ? layerOf(*each) : nullptr;
          if (!own || (other && !areApart(*own, *other)))
            continue;
          std::vector<PhLayer *> layers = PhMorphPieces::layersOf(*own);
          std::erase_if(layers, [&](const PhLayer *layer) {
            const PhComponent *drawn = layer->getEnabledComponent<Shape>();
            if (!drawn)
              drawn = layer->getEnabledComponent<PhRendererLayerComponent>();
            return layer->isLockedInHierarchy() ||
                   drawn->isLockedInHierarchy() ||
                   std::ranges::find(done, layer) != done.end();
          });
          if (layers.empty())
            continue;
          morph.whole = wholeOf(own);
          morph.otherWhole = wholeOf(other);
          if (other)
            morph.turn(layers, goals.pieces);
          else if (own->getEnabledComponent<Shape>())
            morph.turn(*own, *shape);
          isAbove = isAbove || (other && isUnder(*own, *other));
          done.insert(done.end(), layers.begin(), layers.end());
        }
        if (!result.keys.empty() && other && other->isActive() && !isAbove)
          morph.set(*other, "active", PhVariant(false));
        return !result.keys.empty();
      });
  if (!edits.empty())
    edits.insert(edits.end(), std::make_move_iterator(settings.begin()),
                 std::make_move_iterator(settings.end()));
  result.step = PhMotionSteps::stepOf(name, std::move(added), std::move(edits));
  if (!result.step)
    result.keys.clear();
  else if (other && !other->getEnabledComponent<Shape>())
    tellOfTheRest(*other);
  return result;
}

} // namespace PhMorphMotions
