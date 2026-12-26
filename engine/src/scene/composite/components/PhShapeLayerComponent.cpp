#include "scene/composite/components/PhShapeLayerComponent.hpp"

#include "core/PhPathEdits.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhShape2d.hpp"
#include "render/PhShapeOutlines2d.hpp"
#include "render/PhVectorCanvas2d.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhShapeModifierLayerComponents.hpp"
#include "scene/composite/components/PhShapePartLayerComponents.hpp"
#include "scene/composite/components/PhShapeParts.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>
#include <vector>

namespace {

using Kind = PhShapeLayerComponent::Kind;
using Fill = PhShapeLayerComponent::Fill;
using Cap = PhShapeLayerComponent::Cap;
using Spread = PhShapeLayerComponent::Spread;

// Updates an outline has to stay as it is for until it is drawn as a mesh: that
// takes longer to make than its path, and less to draw again. Not the same for
// all, so that those which come to rest together are not all made at once.
int nextWait() {
  static std::atomic<unsigned> made{0};
  return 8 + static_cast<int>(made++ % 64);
}

bool hasArea(const PhVector2f &size) {
  return size.x() > 0.0f && size.y() > 0.0f;
}
bool isCurved(const PhVectorPath &path) {
  return std::ranges::find(path.steps, PhVectorPath::Step::Cubic) !=
         path.steps.end();
}

// The path of one closed outline as points to edit.
void takeOver(PhVectorShape2d &into, const PhVectorPath &path) {
  std::vector<PhSplineKnot2f> knots;
  size_t next = 0;
  for (const auto step : path.steps) {
    if (step == PhVectorPath::Step::Close)
      break;
    if (step == PhVectorPath::Step::Cubic && !knots.empty()) {
      knots.back().outTangent = path.points[next] - knots.back().position;
      knots.emplace_back(path.points[next + 2]);
      knots.back().inTangent = path.points[next + 1] - path.points[next + 2];
      next += 3;
    } else {
      knots.emplace_back(path.points[next++]);
    }
  }
  if (knots.size() > 1 &&
      (knots.front().position - knots.back().position).norm() < 1e-5f) {
    knots.front().inTangent = knots.back().inTangent;
    knots.pop_back();
  }
  into.setClosed(true);
  into.setInterpolation(isCurved(path) ? PhSplineInterpolation::Bezier
                                       : PhSplineInterpolation::Linear);
  into.setKnots(std::move(knots));
}

bool sameKnots(const PhVectorShape2d &a, const PhVectorShape2d &b) {
  return a.interpolation() == b.interpolation() && a.closed() == b.closed() &&
         std::ranges::equal(a.knots(), b.knots(),
                            [](const auto &one, const auto &other) {
                              return one.position == other.position &&
                                     one.inTangent == other.inTangent &&
                                     one.outTangent == other.outTangent;
                            });
}

PhVectorTransform scaling(const PhVector2f &by) {
  return {by.x(), 0.0f, 0.0f, by.y(), 0.0f, 0.0f};
}
PhVectorPath stretched(const PhVectorPath &path, const PhVector2f &by) {
  PhVectorPath made;
  PhPathEdits::append(made, path, scaling(by));
  return made;
}

// The fills and lines beside a shape in their order, and null in the place of
// its own.
template <typename Each>
void eachPart(const PhShapeLayerComponent &shape, const Each &each) {
  const PhLayer *layer = shape.layer();
  if (!layer) {
    each(nullptr);
    return;
  }
  for (auto *component : layer->allComponents())
    if (component == &shape)
      each(nullptr);
    else if (auto *part = dynamic_cast<PhShapePartLayerComponent *>(component);
             part && part->isEnabled())
      each(part);
}

} // namespace

struct PhShapeLayerComponent::Impl {
  Kind kind = Kind::Rectangle;
  float corner = 0.0f;
  int points = 5;
  float inner = 0.5f;
  PhVectorShape2d mask;
  PhVectorShape2d taken; // the path as it was last made of a plain shape

  PhShapeOutline outline;
  PhShapeFillPart fill{PhColor(1.0f, 1.0f, 1.0f, 1.0f)};
  PhShapeLinePart line{PhColor(0.0f, 0.0f, 0.0f, 1.0f), 0.0f};
  bool pathDirty = true;
  bool edgeDirty = true;
  bool soft = false; // whether there is a fill for the edge to be of
  std::vector<Overlay> overlays; // as they were last asked for

  // What the modifiers make of the outline, each of what the one before made.
  struct Stage {
    uint64_t of = 0; // PhShapeModifierLayerComponent::revision
    PhShapeModifierLayerComponent::Content made;
  };
  std::vector<Stage> stages;
  std::vector<PhShapeModifierLayerComponent *> modifiers, repeaters;
  std::vector<uint64_t> repeated; // the repeaters the copies are of
  std::vector<Copy> copies;
  bool copiesDirty = false;
  uint64_t revision = 0;        // of the outline and its copies
  uint64_t edged = 0, seen = 0; // outlines the edge is of, and the last drawn
  bool merged = false;          // a part of a shape above it, which draws it

  bool updateOutline(const PhLayer *layer);
  bool updateCopies();

  const int wait = nextWait();
  int still = 0; // updates since it was another one, up to `wait`

  bool hasCorners() const {
    return kind == Kind::Rectangle || kind == Kind::Polygon ||
           kind == Kind::Star;
  }
  bool hasInside() const { return kind != Kind::Path || mask.closed(); }
  void fadeGammaChanged() {
    outline.fadeGamma = fill.paint.material.fadeGamma = mask.fadeGamma();
  }

  // In the layer's (0, 0)-(1, 1), of the size it has.
  PhVectorPath path() const {
    if (kind == Kind::Path)
      return mask.path();
    if (kind == Kind::Ellipse)
      return PhShapeOutlines2d::ellipse({1.0f, 1.0f});
    const PhVector2f &size = outline.size();
    const bool rounds = corner > 0.0f && hasArea(size);
    const PhVector2f in = rounds ? size : PhVector2f(1.0f, 1.0f);
    const float radius = rounds ? corner : 0.0f;
    PhVectorPath made =
        kind == Kind::Rectangle ? PhShapeOutlines2d::rectangle(in, radius)
        : kind == Kind::Polygon
            ? PhShapeOutlines2d::polygon(in, points, radius)
            : PhShapeOutlines2d::star(in, points, inner, radius);
    for (PhVector2f &point : made.points)
      point = {point.x() / in.x(), point.y() / in.y()};
    return made;
  }
};

// True where it is another.
bool PhShapeLayerComponent::Impl::updateOutline(const PhLayer *layer) {
  const PhVector2f size = layer ? layer->size() : PhVector2f{0.0f, 0.0f};
  modifiers.clear();
  repeaters.clear();
  if (layer && hasArea(size))
    for (auto *component : layer->allComponents())
      if (auto *modifier =
              dynamic_cast<PhShapeModifierLayerComponent *>(component);
          modifier && modifier->isEnabled()) {
        modifier->lookAround();
        (modifier->isRepeating() ? repeaters : modifiers).push_back(modifier);
      }
  if (outline.size() != size) {
    outline.setSize(size);
    copiesDirty = true;
    // They go by pixels.
    if ((corner > 0.0f && hasCorners()) || !modifiers.empty())
      pathDirty = true;
  }
  size_t same = 0;
  while (!pathDirty && same < stages.size() && same < modifiers.size() &&
         stages[same].of == modifiers[same]->revision())
    ++same;
  if (!pathDirty && same == stages.size() && same == modifiers.size())
    return false;
  pathDirty = false;
  if (modifiers.empty()) {
    stages.clear();
    outline.set(path(), hasInside());
    return true;
  }
  PhShapeModifierLayerComponent::Content content;
  if (same > 0)
    content = stages[same - 1].made;
  else
    content = {stretched(path(), size), hasInside(), size};
  stages.resize(modifiers.size());
  for (size_t i = same; i < modifiers.size(); ++i) {
    modifiers[i]->modify(content);
    stages[i] = {modifiers[i]->revision(), content};
  }
  outline.set(stretched(content.path, {1.0f / size.x(), 1.0f / size.y()}),
              content.inside);
  return true;
}
bool PhShapeLayerComponent::Impl::updateCopies() {
  if (!copiesDirty &&
      std::ranges::equal(repeaters, repeated, {},
                         &PhShapeModifierLayerComponent::revision))
    return false;
  copiesDirty = false;
  repeated.clear();
  copies.clear();
  if (repeaters.empty())
    return true;
  const PhVector2f &size = outline.size();
  copies.emplace_back();
  for (const auto *repeater : repeaters) {
    repeated.push_back(repeater->revision());
    repeater->repeat(copies, size);
  }
  for (Copy &copy : copies)
    copy.places = PhVectorTransforms::joined(
        PhVectorTransforms::joined(scaling(size), copy.places),
        scaling({1.0f / size.x(), 1.0f / size.y()}));
  // None at all is not the same as once.
  if (copies.empty())
    copies.push_back({PhVectorTransforms::kIdentity, 0.0f});
  return true;
}

PhShapeLayerComponent::PhShapeLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhShapeLayerComponent::~PhShapeLayerComponent() = default;

template <typename Value>
void PhShapeLayerComponent::set(Value &field, const Value &value,
                                const char *name) {
  if (field == value)
    return;
  field = value;
  notifyPropertyChanged(name);
}
void PhShapeLayerComponent::setOutline(float &field, float value,
                                       const char *name) {
  if (field == value || !std::isfinite(value))
    return;
  _impl->pathDirty = true;
  set(field, value, name);
}
void PhShapeLayerComponent::changed(bool is, const char *name) {
  if (is)
    notifyPropertyChanged(name);
}

Kind PhShapeLayerComponent::kind() const { return _impl->kind; }
void PhShapeLayerComponent::setKind(Kind kind) {
  if (_impl->kind == kind)
    return;
  const bool drawn = !sameKnots(_impl->mask, PhVectorShape2d()) &&
                     !sameKnots(_impl->mask, _impl->taken);
  if (kind == Kind::Path && !drawn) {
    if (layer())
      _impl->outline.setSize(layer()->size());
    takeOver(_impl->mask, _impl->path());
    _impl->taken = _impl->mask;
  }
  _impl->pathDirty = true;
  set(_impl->kind, kind, "shape");
}
float PhShapeLayerComponent::cornerRadius() const { return _impl->corner; }
void PhShapeLayerComponent::setCornerRadius(float radius) {
  setOutline(_impl->corner, std::max(radius, 0.0f), "cornerRadius");
}
int PhShapeLayerComponent::points() const { return _impl->points; }
void PhShapeLayerComponent::setPoints(int count) {
  count = std::clamp(count, 3, 1000);
  _impl->pathDirty = _impl->pathDirty || _impl->points != count;
  set(_impl->points, count, "points");
}
float PhShapeLayerComponent::innerRadius() const { return _impl->inner; }
void PhShapeLayerComponent::setInnerRadius(float radius) {
  setOutline(_impl->inner, std::clamp(radius, 0.0f, 1.0f), "innerRadius");
}
bool PhShapeLayerComponent::hasCorners() const { return _impl->hasCorners(); }
bool PhShapeLayerComponent::hasPoints() const {
  return _impl->kind == Kind::Polygon || _impl->kind == Kind::Star;
}

Fill PhShapeLayerComponent::fill() const { return _impl->fill.paint.fill(); }
void PhShapeLayerComponent::setFill(Fill fill) {
  changed(_impl->fill.paint.setFill(fill), "fill");
}
bool PhShapeLayerComponent::hasGradient() const {
  return _impl->fill.paint.hasGradient();
}
bool PhShapeLayerComponent::isGradientRound() const {
  return _impl->fill.paint.isRound();
}
bool PhShapeLayerComponent::hasGradientEnds() const {
  return _impl->fill.paint.hasEnds();
}
PhColor PhShapeLayerComponent::fillColor() const {
  return _impl->fill.paint.color();
}
void PhShapeLayerComponent::setFillColor(const PhColor &c) {
  changed(_impl->fill.paint.setColor(c), "fillColor");
}
float PhShapeLayerComponent::fillOpacity() const {
  return _impl->fill.paint.opacity();
}
void PhShapeLayerComponent::setFillOpacity(float opacity) {
  changed(_impl->fill.paint.setOpacity(opacity), "fillOpacity");
}
PhGradient PhShapeLayerComponent::fillGradient() const {
  return _impl->fill.paint.gradient();
}
void PhShapeLayerComponent::setFillGradient(const PhGradient &gradient) {
  changed(_impl->fill.paint.setGradient(gradient), "fillGradient");
}
PhVector2f PhShapeLayerComponent::gradientStart() const {
  return _impl->fill.paint.start();
}
void PhShapeLayerComponent::setGradientStart(const PhVector2f &at) {
  changed(_impl->fill.paint.setStart(at), "gradientStart");
}
PhVector2f PhShapeLayerComponent::gradientEnd() const {
  return _impl->fill.paint.end();
}
void PhShapeLayerComponent::setGradientEnd(const PhVector2f &at) {
  changed(_impl->fill.paint.setEnd(at), "gradientEnd");
}
PhVector2f PhShapeLayerComponent::gradientFocus() const {
  return _impl->fill.paint.focus();
}
void PhShapeLayerComponent::setGradientFocus(const PhVector2f &at) {
  changed(_impl->fill.paint.setFocus(at), "gradientFocus");
}
float PhShapeLayerComponent::gradientAspect() const {
  return _impl->fill.paint.aspect();
}
void PhShapeLayerComponent::setGradientAspect(float aspect) {
  changed(_impl->fill.paint.setAspect(aspect), "gradientAspect");
}
PhVectorPaint::Spread PhShapeLayerComponent::gradientSpread() const {
  return _impl->fill.paint.spread();
}
void PhShapeLayerComponent::setGradientSpread(Spread spread) {
  changed(_impl->fill.paint.setSpread(spread), "gradientSpread");
}

const PhVectorShape2d &PhShapeLayerComponent::vectorShape() const {
  return _impl->mask;
}
void PhShapeLayerComponent::setVectorShape(PhVectorShape2d m) {
  _impl->mask = std::move(m);
  _impl->fadeGammaChanged();
  _impl->pathDirty = true;
  notifyPropertyChanged("vectorShape");
}

PhSplineInterpolation PhShapeLayerComponent::interpolation() const {
  return _impl->mask.interpolation();
}
void PhShapeLayerComponent::setInterpolation(PhSplineInterpolation i) {
  _impl->mask.setInterpolation(i);
  _impl->pathDirty = true;
  notifyPropertyChanged("vectorShape");
}

float PhShapeLayerComponent::fadeWidth() const {
  return _impl->mask.fadeWidth();
}
void PhShapeLayerComponent::setFadeWidth(float w) {
  _impl->mask.setFadeWidth(w);
  _impl->edgeDirty = true;
  notifyPropertyChanged("vectorShape");
}

float PhShapeLayerComponent::fadeGamma() const {
  return _impl->mask.fadeGamma();
}
void PhShapeLayerComponent::setFadeGamma(float gamma) {
  _impl->mask.setFadeGamma(gamma);
  _impl->fadeGammaChanged();
  notifyPropertyChanged("vectorShape");
}

bool PhShapeLayerComponent::closed() const { return _impl->mask.closed(); }
void PhShapeLayerComponent::setClosed(bool closed) {
  if (_impl->mask.closed() == closed)
    return;
  _impl->mask.setClosed(closed);
  _impl->pathDirty = true;
  notifyPropertyChanged("vectorShape");
}

PhColor PhShapeLayerComponent::lineColor() const {
  return _impl->line.paint.color();
}
void PhShapeLayerComponent::setLineColor(const PhColor &c) {
  changed(_impl->line.paint.setColor(c), "lineColor");
}
float PhShapeLayerComponent::lineWidth() const { return _impl->line.width(); }
void PhShapeLayerComponent::setLineWidth(float width) {
  changed(_impl->line.setWidth(width), "lineWidth");
}
Cap PhShapeLayerComponent::lineCap() const { return _impl->line.cap(); }
void PhShapeLayerComponent::setLineCap(Cap cap) {
  changed(_impl->line.setCap(cap), "lineCap");
}
PhShapeLayerComponent::Join PhShapeLayerComponent::lineJoin() const {
  return _impl->line.join();
}
void PhShapeLayerComponent::setLineJoin(Join join) {
  changed(_impl->line.setJoin(join), "lineJoin");
}
float PhShapeLayerComponent::miterLimit() const {
  return _impl->line.miterLimit();
}
void PhShapeLayerComponent::setMiterLimit(float limit) {
  changed(_impl->line.setMiterLimit(limit), "miterLimit");
}
float PhShapeLayerComponent::dash() const { return _impl->line.dash(); }
void PhShapeLayerComponent::setDash(float length) {
  changed(_impl->line.setDash(length), "dash");
}
float PhShapeLayerComponent::gap() const { return _impl->line.gap(); }
void PhShapeLayerComponent::setGap(float length) {
  changed(_impl->line.setGap(length), "gap");
}
float PhShapeLayerComponent::dashOffset() const {
  return _impl->line.dashOffset();
}
void PhShapeLayerComponent::setDashOffset(float length) {
  changed(_impl->line.setDashOffset(length), "dashOffset");
}
float PhShapeLayerComponent::lineStart() const { return _impl->line.from(); }
void PhShapeLayerComponent::setLineStart(float at) {
  changed(_impl->line.setFrom(at), "lineStart");
}
float PhShapeLayerComponent::lineEnd() const { return _impl->line.to(); }
void PhShapeLayerComponent::setLineEnd(float at) {
  changed(_impl->line.setTo(at), "lineEnd");
}

PhVector2f PhShapeLayerComponent::preferredLayerSize() const {
  for (const PhLayer *n = layer(); n; n = n->parent())
    if (n->getComponent<PhCanvasLayerComponent>()) {
      const PhVector2f canvas = n->size();
      if (_impl->kind == Kind::Path)
        return canvas;
      const float side = std::round(std::min(canvas.x(), canvas.y()) * 0.4f);
      return {side, side};
    }
  return {0.0f, 0.0f};
}

uint64_t PhShapeLayerComponent::bringUpToDate() {
  static std::atomic<uint64_t> last{0};
  const bool outline = _impl->updateOutline(layer());
  if (_impl->updateCopies() || outline)
    _impl->revision = ++last;
  return _impl->revision;
}
PhVectorPath PhShapeLayerComponent::insides() const {
  PhVectorPath made;
  const PhShapeOutline &outline = _impl->outline;
  if (!outline.hasInside())
    return made;
  const PhVectorTransform size = scaling(outline.size());
  if (_impl->copies.empty())
    PhPathEdits::append(made, outline.path(), size);
  for (const Copy &copy : _impl->copies)
    if (copy.opacity > 0.0f)
      PhPathEdits::append(made, outline.path(),
                          PhVectorTransforms::joined(copy.places, size));
  return made;
}

PhVectorPath PhShapeLayerComponent::madePath() const {
  return stretched(_impl->outline.path(), _impl->outline.size());
}

const PhShape2d *PhShapeLayerComponent::shape() const {
  if (_impl->merged)
    return nullptr;
  return _impl->fill.shape(_impl->outline);
}
std::span<const PhShapeProvider2d::Overlay>
PhShapeLayerComponent::overlays() const {
  auto &all = _impl->overlays;
  all.clear();
  if (_impl->merged)
    return all;
  bool under = true;
  const auto add = [&](Overlay overlay) {
    overlay.under = under;
    if (overlay.shape && !overlay.shape->empty())
      all.push_back(overlay);
  };
  eachPart(*this, [&](PhShapePartLayerComponent *part) {
    if (!part)
      under = false;
    add(part ? part->mesh(_impl->outline)
             : Overlay{_impl->line.shape(_impl->outline),
                       &_impl->line.paint.material});
  });
  return all;
}
std::span<const PhShapeProvider2d::Copy> PhShapeLayerComponent::copies() const {
  return _impl->copies;
}
std::vector<PhVectorTransform> PhShapeLayerComponent::shownParts() const {
  std::vector<PhVectorTransform> parts;
  for (const Copy &copy : _impl->copies)
    if (copy.opacity > 0.0f)
      parts.push_back(copy.places);
  return parts;
}
PhMaterial2d *PhShapeLayerComponent::material() const {
  return &_impl->fill.paint.material;
}

bool PhShapeLayerComponent::isPaths() const {
  // A soft edge is a texture.
  return _impl->still < _impl->wait && !_impl->outline.coverage();
}

void PhShapeLayerComponent::drawPaths(PhVectorCanvas2d &canvas,
                                      const PhVectorTransform &places,
                                      const Look &look) const {
  if (_impl->merged)
    return;
  const auto draw = [&](const PhVectorTransform &to, const Look &as) {
    eachPart(*this, [&](const PhShapePartLayerComponent *part) {
      if (part) {
        part->drawPart(canvas, _impl->outline, to, as);
        return;
      }
      _impl->fill.draw(canvas, _impl->outline, to, as);
      _impl->line.draw(canvas, _impl->outline, to, as);
    });
  };
  if (_impl->copies.empty())
    draw(places, look);
  for (const Copy &copy : _impl->copies) {
    Look as = look;
    as.opacity *= copy.opacity;
    if (as.opacity > 0.0f)
      draw(PhVectorTransforms::joined(copy.places, places), as);
  }
}

void PhShapeLayerComponent::onUpdateContent() {
  bringUpToDate();
  _impl->merged = layer() && PhShapeMergeLayerComponent::takes(*layer());
  bool soft = false;
  if (_impl->mask.fadeWidth() > 0.0f)
    eachPart(*this, [&](const PhShapePartLayerComponent *part) {
      soft = soft || (part ? part->isFilled() : fill() != Fill::None);
    });

  // A shape above it may have brought it up to date before.
  const uint64_t outline = _impl->outline.revision();
  bool moves = _impl->seen != outline;
  _impl->seen = outline;
  if (_impl->edged != outline || _impl->edgeDirty || _impl->soft != soft)
    _impl->outline.setEdge(_impl->mask, soft);
  _impl->edged = outline;
  _impl->soft = soft;
  _impl->edgeDirty = false;
  eachPart(*this, [&](PhShapePartLayerComponent *part) {
    if (part) {
      moves = part->updatePart(_impl->outline) || moves;
      return;
    }
    _impl->fill.update(_impl->outline);
    moves = _impl->line.update(_impl->outline) || moves;
  });
  _impl->still = moves ? 0 : std::min(_impl->still + 1, _impl->wait);
}

void PhShapeLayerComponent::onStart() { _impl->pathDirty = true; }

PH_REGISTRATION {
  PhType<PhShapeLayerComponent> type("ShapeLayerComponent");
  type.module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      // What it was called while it could only be a path.
      .formerName(
          "VectorShapeLayerComponent",
          {{"shape", static_cast<int>(Kind::Path)}, {"miterLimit", 2.0f}})
      .typeMeta(PhMeta::NodePreset, "Shape")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .typeMeta(
          PhMeta::ExclusiveRoles,
          phExclusiveRoles(PhShapeProvider2d::Role, PhMaterialProvider2d::Role))
      .typeMeta(PhMeta::EditComponent, "PathEditLayerComponent")
      .beginEnum<Kind>("ShapeKind")
      .value("Rectangle", Kind::Rectangle)
      .value("Ellipse", Kind::Ellipse)
      .value("Polygon", Kind::Polygon)
      .value("Star", Kind::Star)
      .value("Path", Kind::Path)
      .endEnum()
      .beginEnum<Fill>("ShapeFill")
      .value("None", Fill::None)
      .value("Solid", Fill::Solid)
      .value("Linear", Fill::Linear)
      .value("Radial", Fill::Radial)
      .value("Angular", Fill::Angular)
      .endEnum()
      .beginEnum<Spread>("GradientSpread")
      .value("Pad", Spread::Pad)
      .value("Reflect", Spread::Reflect)
      .value("Repeat", Spread::Repeat)
      .endEnum()
      .beginEnum<Cap>("ShapeLineCap")
      .value("Auto", Cap::Auto)
      .value("Round", Cap::Round)
      .value("Flat", Cap::Flat)
      .value("Square", Cap::Square)
      .endEnum()
      .beginEnum<PhShapeLayerComponent::Join>("ShapeLineJoin")
      .value("Miter", PhShapeLayerComponent::Join::Miter)
      .value("Round", PhShapeLayerComponent::Join::Round)
      .value("Bevel", PhShapeLayerComponent::Join::Bevel)
      .endEnum()
      .property("shape", &PhShapeLayerComponent::kind,
                &PhShapeLayerComponent::setKind)
      .meta(PhMeta::Description, "A Path is edited in the viewport, where a "
                                 "double-click makes a corner "
                                 "round or a round point a corner, and Alt "
                                 "moves one handle alone. Made "
                                 "one, a shape keeps its outline.")
      .readOnlyProperty("hasCorners", &PhShapeLayerComponent::hasCorners)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("hasPoints", &PhShapeLayerComponent::hasPoints)
      .meta(PhMeta::EditorVisible, false)
      .property("cornerRadius", &PhShapeLayerComponent::cornerRadius,
                &PhShapeLayerComponent::setCornerRadius)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::EditorVisibleWhen, "hasCorners")
      .meta(PhMeta::Description,
            "In pixels of the layer, as far as there is room for it.")
      .property("points", &PhShapeLayerComponent::points,
                &PhShapeLayerComponent::setPoints)
      .meta(PhMeta::Min, 3)
      .meta(PhMeta::Max, 1000)
      .meta(PhMeta::EditorVisibleWhen, "hasPoints")
      .property("innerRadius", &PhShapeLayerComponent::innerRadius,
                &PhShapeLayerComponent::setInnerRadius)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::EditorVisibleWhen, "shape")
      .meta(PhMeta::EditorVisibleEquals, Kind::Star)
      .meta(PhMeta::Description,
            "How far out the corners between the points are: 1 is as far as "
            "the points.");
  phRegisterShapeFill(type);
  type.property("interpolation", &PhShapeLayerComponent::interpolation,
                &PhShapeLayerComponent::setInterpolation)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisibleWhen, "shape")
      .meta(PhMeta::EditorVisibleEquals, Kind::Path)
      .property("fadeWidth", &PhShapeLayerComponent::fadeWidth,
                &PhShapeLayerComponent::setFadeWidth)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .property("fadeGamma", &PhShapeLayerComponent::fadeGamma,
                &PhShapeLayerComponent::setFadeGamma)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0.01)
      .property("closed", &PhShapeLayerComponent::closed,
                &PhShapeLayerComponent::setClosed)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisibleWhen, "shape")
      .meta(PhMeta::EditorVisibleEquals, Kind::Path)
      .meta(PhMeta::Description,
            "Without it this is a line from the first point to the last, and "
            "nothing is filled.")
      .property("lineWidth", &PhShapeLayerComponent::lineWidth,
                &PhShapeLayerComponent::setLineWidth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Of a line along the outline, in pixels of the layer. 0 is none.")
      .property("lineColor", &PhShapeLayerComponent::lineColor,
                &PhShapeLayerComponent::setLineColor);
  phRegisterShapeLine(type);
  type
      // The mask value carries the outline + fade + persistence; edited via the
      // viewport handles, not a raw inspector row.
      .property("vectorShape", &PhShapeLayerComponent::vectorShape,
                &PhShapeLayerComponent::setVectorShape)
      .meta(PhMeta::Label, "path")
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::EditorVisibleWhen, "shape")
      .meta(PhMeta::EditorVisibleEquals, Kind::Path);
}
