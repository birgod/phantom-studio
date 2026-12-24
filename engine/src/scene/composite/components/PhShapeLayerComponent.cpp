#include "scene/composite/components/PhShapeLayerComponent.hpp"

#include "core/PhImage.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhDrawing.hpp"
#include "render/PhShape2d.hpp"
#include "render/PhShapeOutlines2d.hpp"
#include "render/PhVectorCanvas2d.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhVectorShapeMaterial2d.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iterator>
#include <utility>
#include <vector>

namespace {

using Kind = PhShapeLayerComponent::Kind;
using Fill = PhShapeLayerComponent::Fill;
using Cap = PhShapeLayerComponent::Cap;

// How far a curve may be off, in pixels of the layer.
constexpr float kTolerance = 0.02f;

// Where a gradient is until somebody says so: across, or from the middle out.
struct Ends {
  PhVector2f start, end;
};
Ends usualEnds(Fill fill) {
  if (fill == Fill::Radial)
    return {{0.5f, 0.5f}, {1.0f, 0.5f}};
  return {{0.0f, 0.5f}, {1.0f, 0.5f}};
}

// Updates an outline has to stay as it is for until it is drawn as a mesh: that
// takes longer to make than its path, and less to draw again. Not the same for
// all, so that those which come to rest together are not all made at once.
int nextWait() {
  static std::atomic<unsigned> made{0};
  return 8 + static_cast<int>(made++ % 64);
}

PhVectorTransform scaling(const PhVector2f &by) {
  return {by.x(), 0.0f, 0.0f, by.y(), 0.0f, 0.0f};
}
bool hasArea(const PhVector2f &size) {
  return size.x() > 0.0f && size.y() > 0.0f;
}
bool isFinite(const PhVector2f &at) {
  return std::isfinite(at.x()) && std::isfinite(at.y());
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

} // namespace

struct PhShapeLayerComponent::Impl {
  Kind kind = Kind::Rectangle;
  float corner = 0.0f;
  int points = 5;
  float inner = 0.5f;
  PhVectorShape2d mask;
  PhVectorShape2d taken; // the path as it was last made of a plain shape

  Fill fill = Fill::Solid;
  PhGradient gradient{{{0.0f, PhColor(1.0f, 1.0f, 1.0f, 1.0f)},
                       {1.0f, PhColor(0.0f, 0.0f, 0.0f, 1.0f)}}};
  Ends ends = usualEnds(Fill::Linear);

  PhVectorShapeMaterial2d material; // holds the fill
  PhImageTextureResource distanceField{PhTextureWrap::ClampToEdge};
  PhVectorPath path;              // in the layer's (0, 0)-(1, 1)
  PhVector2f size{0.0f, 0.0f};    // of the layer it was made for
  bool pathDirty = true;          // and the distance field
  bool paintDirty = true;         // of a gradient
  PhShape2d shape;                // what is inside as a mesh, or the field's
                                  // quad
  bool meshDirty = false;         // made of the path once it is asked for
  PhVector2f meshFor{0.0f, 0.0f}; // the size its curves are cut for

  PhDrawing::Pen pen;
  Cap cap = Cap::Auto;
  Join join = Join::Miter;
  float miterLimit = 4.0f;
  PhVectorShapeMaterial2d lineMaterial;
  // The pieces of the line in pixels of the layer, those with round ends and
  // those with flat ones.
  std::array<PhVectorPath, 2> pieces;
  PhShape2d line; // as a mesh
  bool lineDirty = true;
  bool lineMeshDirty = false;

  const int wait = nextWait();
  int still = 0; // updates since it was another one, up to `wait`

  void outlineChanged() { pathDirty = lineDirty = true; }

  bool hasCorners() const {
    return kind == Kind::Rectangle || kind == Kind::Polygon ||
           kind == Kind::Star;
  }
  bool hasGradient() const {
    return fill == Fill::Linear || fill == Fill::Radial;
  }
  bool isFilled() const {
    return fill != Fill::None && (kind != Kind::Path || mask.closed());
  }

  // In the layer's (0, 0)-(1, 1), of the size it has.
  PhVectorPath outline() const {
    if (kind == Kind::Path)
      return mask.path();
    if (kind == Kind::Ellipse)
      return PhShapeOutlines2d::ellipse({1.0f, 1.0f});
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

  // How a piece of the line is drawn, whichever way.
  PhVectorPen penOf(bool flat) const {
    using End = PhOutlines::Pen::Cap;
    PhVectorPen how;
    how.width = pen.width;
    how.join = join;
    how.miterLimit = miterLimit;
    how.tolerance = kTolerance;
    how.cap = cap == Cap::Round                              ? End::Round
              : cap == Cap::Square                           ? End::Square
              : cap == Cap::Flat || flat || pen.width < 2.0f ? End::Butt
                                                             : End::Round;
    return how;
  }

  void rebuildLine() {
    lineDirty = false;
    lineMeshDirty = true;
    pieces = {};
    if (!(pen.width > 0.0f) || !hasArea(size))
      return;
    // All of it stays a curve: that is less to draw than its pieces.
    const bool dashed = pen.dash > 0.0f && pen.gap > 0.0f;
    if (!dashed && pen.from == 0.0f && pen.to == 1.0f) {
      pieces[0] = path;
      for (PhVector2f &point : pieces[0].points)
        point = {point.x() * size.x(), point.y() * size.y()};
      return;
    }
    PhDrawing drawing;
    for (const PhVectorPath::Line &way :
         path.lines(scaling(size), 2.0f * kTolerance)) {
      pen.closed = way.closed;
      drawing.line(way.points, PhColor::White, pen);
    }
    for (const auto &part : drawing.parts())
      for (const PhDrawing::Mark &piece : *part) {
        PhVectorPath &into = pieces[piece.flat ? 1 : 0];
        const auto &way = piece.points;
        // One that comes back to where it began has no ends.
        const bool closed =
            way.size() > 3 && (way.front() - way.back()).norm() <= 1e-3f;
        for (size_t i = 0; i + (closed ? 1 : 0) < way.size(); ++i)
          i == 0 ? into.moveTo(way[i]) : into.lineTo(way[i]);
        if (closed)
          into.close();
      }
  }
  // Of outlines in pixels, in the layer's (0, 0)-(1, 1).
  static void mesh(PhShape2d &into, std::span<const PhOutlines::Outline> of,
                   const PhVector2f &size, bool withPlaces) {
    const PhOutlines::Triangles made = PhOutlines::triangles(of, false);
    into.layout =
        withPlaces ? PhVertexLayout2d::PosUV : PhVertexLayout2d::PosAlpha;
    into.vertices.clear();
    into.vertices.reserve(made.points.size() * (withPlaces ? 4 : 3));
    for (const PhVector2f &point : made.points) {
      const float x = point.x() / size.x(), y = point.y() / size.y();
      into.vertices.insert(into.vertices.end(), {x, y});
      if (withPlaces)
        into.vertices.insert(into.vertices.end(), {x, y});
      else
        into.vertices.push_back(1.0f);
    }
    into.indices = made.indices;
    ++into.revision;
  }

  void meshLine() {
    lineMeshDirty = false;
    std::vector<PhOutlines::Outline> all;
    for (size_t flat = 0; flat < pieces.size(); ++flat)
      for (const PhVectorPath::Line &piece :
           pieces[flat].lines(PhVectorTransforms::kIdentity, kTolerance))
        std::ranges::move(
            PhOutlines::stroke(piece.points, piece.closed, penOf(flat == 1)),
            std::back_inserter(all));
    mesh(line, all, size, false);
  }

  void rebuild() {
    pathDirty = false;
    path = outline();
    meshDirty = false;
    if (isFilled() && mask.fadeWidth() > 0.0f) {
      std::vector<PhOutlines::Outline> rings;
      for (auto &way : path.lines(PhVectorTransforms::kIdentity, 2e-4f))
        rings.push_back(std::move(way.points));
      const PhVectorShapeDistanceField field =
          PhVectorShapeDistanceField::of(rings, mask.fadeWidth(), 1024);
      if (!field.empty()) {
        shape.layout = PhVertexLayout2d::PosUV;
        shape.vertices = {
            field.minimum.x(), field.minimum.y(), 0.0f, 0.0f,
            field.maximum.x(), field.minimum.y(), 1.0f, 0.0f,
            field.maximum.x(), field.maximum.y(), 1.0f, 1.0f,
            field.minimum.x(), field.maximum.y(), 0.0f, 1.0f,
        };
        shape.indices = {0, 1, 2, 0, 2, 3};
        const PhVector2f extent = field.maximum - field.minimum;
        material.toShape = {
            extent.x(),       0.0f, 0.0f, extent.y(), field.minimum.x(),
            field.minimum.y()};

        auto image = std::make_shared<PhImage>(field.width, field.height,
                                               PhPixelFormat::R8);
        std::memcpy(image->data(), field.alphas.data(), field.alphas.size());
        distanceField.setImage(std::move(image));
        distanceField.prepareGpuResources();
        material.setDistanceFieldTexture(&distanceField);
        ++shape.revision;
        return;
      }
    }

    material.setDistanceFieldTexture(nullptr);
    material.toShape = PhVectorTransforms::kIdentity;
    meshDirty = true;
  }

  void meshShape() {
    meshDirty = false;
    meshFor = hasArea(size) ? size : PhVector2f(1000.0f, 1000.0f);
    std::vector<PhOutlines::Outline> rings;
    if (isFilled())
      for (auto &way : path.lines(scaling(meshFor), kTolerance))
        rings.push_back(std::move(way.points));
    mesh(shape, rings, meshFor, hasGradient());
  }

  // The gradient, in the layer's (0, 0)-(1, 1).
  void rebuildPaint() {
    paintDirty = false;
    PhVectorPaint &paint = material.paint;
    paint.stops.clear();
    if (!hasGradient()) {
      paint.kind = PhVectorPaint::Kind::Solid;
      return;
    }
    paint.kind = fill == Fill::Linear ? PhVectorPaint::Kind::Linear
                                      : PhVectorPaint::Kind::Radial;
    for (const PhGradientStop &stop : gradient.stops())
      paint.stops.push_back({stop.position, stop.color});
    if (paint.stops.empty())
      paint.stops.push_back({0.0f, PhColor::White});
    // Along the way it goes and across it, in pixels.
    const PhVector2f in = hasArea(size) ? size : PhVector2f(1.0f, 1.0f);
    const PhVector2f from(ends.start.x() * in.x(), ends.start.y() * in.y());
    PhVector2f way(ends.end.x() * in.x() - from.x(),
                   ends.end.y() * in.y() - from.y());
    if (way.norm() < 1e-3f)
      way = {1e-3f, 0.0f};
    const PhVector2f along(way * (1.0f / way.squaredNorm()));
    paint.toGradient = PhVectorTransforms::joined(
        scaling(in),
        {along.x(), -along.y(), along.y(), along.x(), -from.dot(along),
         from.x() * along.y() - from.y() * along.x()});
  }
};

PhShapeLayerComponent::PhShapeLayerComponent()
    : _impl(std::make_unique<Impl>()) {
  _impl->material.fillColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  _impl->lineMaterial.fillColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  _impl->pen.width = 0.0f;
}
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
  _impl->outlineChanged();
  set(field, value, name);
}
void PhShapeLayerComponent::setLine(float &field, float value,
                                    const char *name) {
  if (field == value || !std::isfinite(value))
    return;
  _impl->lineDirty = true;
  set(field, value, name);
}

Kind PhShapeLayerComponent::kind() const { return _impl->kind; }
void PhShapeLayerComponent::setKind(Kind kind) {
  if (_impl->kind == kind)
    return;
  const bool drawn = !sameKnots(_impl->mask, PhVectorShape2d()) &&
                     !sameKnots(_impl->mask, _impl->taken);
  if (kind == Kind::Path && !drawn) {
    if (layer())
      _impl->size = layer()->size();
    takeOver(_impl->mask, _impl->outline());
    _impl->taken = _impl->mask;
  }
  _impl->paintDirty = true;
  _impl->outlineChanged();
  set(_impl->kind, kind, "shape");
}
float PhShapeLayerComponent::cornerRadius() const { return _impl->corner; }
void PhShapeLayerComponent::setCornerRadius(float radius) {
  setOutline(_impl->corner, std::max(radius, 0.0f), "cornerRadius");
}
int PhShapeLayerComponent::points() const { return _impl->points; }
void PhShapeLayerComponent::setPoints(int count) {
  count = std::clamp(count, 3, 1000);
  if (_impl->points != count)
    _impl->outlineChanged();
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

Fill PhShapeLayerComponent::fill() const { return _impl->fill; }
void PhShapeLayerComponent::setFill(Fill fill) {
  if (_impl->fill == fill)
    return;
  const Ends before = usualEnds(_impl->fill);
  if (_impl->ends.start == before.start && _impl->ends.end == before.end)
    _impl->ends = usualEnds(fill);
  // What is filled at all, and the corners of a gradient, are others.
  _impl->pathDirty = _impl->paintDirty = true;
  set(_impl->fill, fill, "fill");
}
bool PhShapeLayerComponent::hasGradient() const { return _impl->hasGradient(); }
PhColor PhShapeLayerComponent::fillColor() const {
  return _impl->material.fillColor;
}
void PhShapeLayerComponent::setFillColor(const PhColor &c) {
  set(_impl->material.fillColor, c, "fillColor");
}
PhGradient PhShapeLayerComponent::fillGradient() const {
  return _impl->gradient;
}
void PhShapeLayerComponent::setFillGradient(const PhGradient &gradient) {
  _impl->paintDirty = true;
  set(_impl->gradient, gradient, "fillGradient");
}
PhVector2f PhShapeLayerComponent::gradientStart() const {
  return _impl->ends.start;
}
void PhShapeLayerComponent::setGradientStart(const PhVector2f &at) {
  if (!isFinite(at))
    return;
  _impl->paintDirty = true;
  set(_impl->ends.start, at, "gradientStart");
}
PhVector2f PhShapeLayerComponent::gradientEnd() const {
  return _impl->ends.end;
}
void PhShapeLayerComponent::setGradientEnd(const PhVector2f &at) {
  if (!isFinite(at))
    return;
  _impl->paintDirty = true;
  set(_impl->ends.end, at, "gradientEnd");
}

const PhVectorShape2d &PhShapeLayerComponent::vectorShape() const {
  return _impl->mask;
}
void PhShapeLayerComponent::setVectorShape(PhVectorShape2d m) {
  _impl->material.fadeGamma = m.fadeGamma();
  _impl->mask = std::move(m);
  _impl->outlineChanged();
  notifyPropertyChanged("vectorShape");
}

PhSplineInterpolation PhShapeLayerComponent::interpolation() const {
  return _impl->mask.interpolation();
}
void PhShapeLayerComponent::setInterpolation(PhSplineInterpolation i) {
  _impl->mask.setInterpolation(i);
  _impl->outlineChanged();
  notifyPropertyChanged("vectorShape");
}

float PhShapeLayerComponent::fadeWidth() const {
  return _impl->mask.fadeWidth();
}
void PhShapeLayerComponent::setFadeWidth(float w) {
  _impl->mask.setFadeWidth(w);
  _impl->pathDirty = true;
  notifyPropertyChanged("vectorShape");
}

float PhShapeLayerComponent::fadeGamma() const {
  return _impl->mask.fadeGamma();
}
void PhShapeLayerComponent::setFadeGamma(float gamma) {
  _impl->mask.setFadeGamma(gamma);
  _impl->material.fadeGamma = _impl->mask.fadeGamma();
  notifyPropertyChanged("vectorShape");
}

bool PhShapeLayerComponent::closed() const { return _impl->mask.closed(); }
void PhShapeLayerComponent::setClosed(bool closed) {
  if (_impl->mask.closed() == closed)
    return;
  _impl->mask.setClosed(closed);
  _impl->outlineChanged();
  notifyPropertyChanged("vectorShape");
}

PhColor PhShapeLayerComponent::lineColor() const {
  return _impl->lineMaterial.fillColor;
}
void PhShapeLayerComponent::setLineColor(const PhColor &c) {
  set(_impl->lineMaterial.fillColor, c, "lineColor");
}
float PhShapeLayerComponent::lineWidth() const { return _impl->pen.width; }
void PhShapeLayerComponent::setLineWidth(float width) {
  setLine(_impl->pen.width, std::max(width, 0.0f), "lineWidth");
}
Cap PhShapeLayerComponent::lineCap() const { return _impl->cap; }
void PhShapeLayerComponent::setLineCap(Cap cap) {
  _impl->lineDirty = _impl->lineDirty || _impl->cap != cap;
  set(_impl->cap, cap, "lineCap");
}
PhShapeLayerComponent::Join PhShapeLayerComponent::lineJoin() const {
  return _impl->join;
}
void PhShapeLayerComponent::setLineJoin(Join join) {
  _impl->lineDirty = _impl->lineDirty || _impl->join != join;
  set(_impl->join, join, "lineJoin");
}
float PhShapeLayerComponent::miterLimit() const { return _impl->miterLimit; }
void PhShapeLayerComponent::setMiterLimit(float limit) {
  setLine(_impl->miterLimit, std::max(limit, 1.0f), "miterLimit");
}
float PhShapeLayerComponent::dash() const { return _impl->pen.dash; }
void PhShapeLayerComponent::setDash(float length) {
  setLine(_impl->pen.dash, std::max(length, 0.0f), "dash");
}
float PhShapeLayerComponent::gap() const { return _impl->pen.gap; }
void PhShapeLayerComponent::setGap(float length) {
  setLine(_impl->pen.gap, std::max(length, 0.0f), "gap");
}
float PhShapeLayerComponent::dashOffset() const {
  return _impl->pen.dashOffset;
}
void PhShapeLayerComponent::setDashOffset(float length) {
  setLine(_impl->pen.dashOffset, length, "dashOffset");
}
float PhShapeLayerComponent::lineStart() const { return _impl->pen.from; }
void PhShapeLayerComponent::setLineStart(float at) {
  setLine(_impl->pen.from, at, "lineStart");
}
float PhShapeLayerComponent::lineEnd() const { return _impl->pen.to; }
void PhShapeLayerComponent::setLineEnd(float at) {
  setLine(_impl->pen.to, at, "lineEnd");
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

const PhShape2d *PhShapeLayerComponent::shape() const {
  if (_impl->meshDirty)
    _impl->meshShape();
  return &_impl->shape;
}
PhShapeProvider2d::Overlay PhShapeLayerComponent::overlay() const {
  if (_impl->lineMeshDirty)
    _impl->meshLine();
  if (_impl->line.empty())
    return {};
  return {&_impl->line, &_impl->lineMaterial};
}
PhMaterial2d *PhShapeLayerComponent::material() const {
  return &_impl->material;
}

bool PhShapeLayerComponent::isPaths() const {
  // One that is faded has a texture.
  return _impl->still < _impl->wait && !_impl->material.textureResource();
}

void PhShapeLayerComponent::drawPaths(PhVectorCanvas2d &canvas,
                                      const PhVectorTransform &places,
                                      const Look &look) const {
  const auto paintOf = [&](const PhVectorShapeMaterial2d &material) {
    PhVectorCanvas2d::Paint paint(material.tinted(look.tint));
    paint.opacity = look.opacity;
    paint.blend = look.blend;
    return paint;
  };
  if (_impl->isFilled())
    canvas.fill(_impl->path, places, paintOf(_impl->material));
  const PhVector2f &size = _impl->size;
  for (size_t flat = 0; flat < _impl->pieces.size(); ++flat) {
    const PhVectorPath &path = _impl->pieces[flat];
    if (!path.steps.empty())
      canvas.stroke(path,
                    PhVectorTransforms::joined(
                        scaling({1.0f / size.x(), 1.0f / size.y()}), places),
                    _impl->penOf(flat == 1), paintOf(_impl->lineMaterial));
  }
}

void PhShapeLayerComponent::onUpdateContent() {
  const PhVector2f size = layer() ? layer()->size() : PhVector2f{0.0f, 0.0f};
  if (_impl->size != size) {
    _impl->size = size;
    _impl->lineDirty = true;
    _impl->paintDirty = _impl->paintDirty || _impl->hasGradient();
    if (_impl->corner > 0.0f && _impl->hasCorners())
      _impl->pathDirty = true;
    // Curves that were cut for a much smaller one would show it.
    else if (!_impl->material.textureResource() && isCurved(_impl->path) &&
             (size.x() > _impl->meshFor.x() * 1.5f ||
              size.y() > _impl->meshFor.y() * 1.5f))
      _impl->meshDirty = true;
  }
  if (_impl->pathDirty || (_impl->lineDirty && _impl->pen.width > 0.0f))
    _impl->still = 0;
  else if (_impl->still < _impl->wait)
    ++_impl->still;
  if (_impl->pathDirty)
    _impl->rebuild();
  if (_impl->lineDirty)
    _impl->rebuildLine();
  if (_impl->paintDirty)
    _impl->rebuildPaint();
}

void PhShapeLayerComponent::onStart() { _impl->outlineChanged(); }

PH_REGISTRATION {
  PhType<PhShapeLayerComponent>("ShapeLayerComponent")
      .module("SceneComposite")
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
      .readOnlyProperty("hasGradient", &PhShapeLayerComponent::hasGradient)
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
            "the points.")
      .property("fill", &PhShapeLayerComponent::fill,
                &PhShapeLayerComponent::setFill)
      .property("fillColor", &PhShapeLayerComponent::fillColor,
                &PhShapeLayerComponent::setFillColor)
      .meta(PhMeta::EditorVisibleWhen, "fill")
      .meta(PhMeta::EditorVisibleEquals, Fill::Solid)
      .property("fillGradient", &PhShapeLayerComponent::fillGradient,
                &PhShapeLayerComponent::setFillGradient)
      .meta(PhMeta::EditorVisibleWhen, "hasGradient")
      .property("gradientStart", &PhShapeLayerComponent::gradientStart,
                &PhShapeLayerComponent::setGradientStart)
      .meta(PhMeta::EditorVisibleWhen, "hasGradient")
      .meta(PhMeta::Description,
            "Where the gradient begins, or the middle of a radial one: 0 to 1 "
            "across the layer and up.")
      .property("gradientEnd", &PhShapeLayerComponent::gradientEnd,
                &PhShapeLayerComponent::setGradientEnd)
      .meta(PhMeta::EditorVisibleWhen, "hasGradient")
      .meta(PhMeta::Description,
            "Where the gradient ends, or a place on the rim of a radial one.")
      .property("interpolation", &PhShapeLayerComponent::interpolation,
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
                &PhShapeLayerComponent::setLineColor)
      .property("lineCap", &PhShapeLayerComponent::lineCap,
                &PhShapeLayerComponent::setLineCap)
      .meta(PhMeta::Description,
            "The ends of the line. Auto is round there, and flat at the ends "
            "of dashes.")
      .property("lineJoin", &PhShapeLayerComponent::lineJoin,
                &PhShapeLayerComponent::setLineJoin)
      .property("miterLimit", &PhShapeLayerComponent::miterLimit,
                &PhShapeLayerComponent::setMiterLimit)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::EditorVisibleWhen, "lineJoin")
      .meta(PhMeta::EditorVisibleEquals, PhShapeLayerComponent::Join::Miter)
      .meta(PhMeta::Description,
            "How far a pointed corner may reach out, in widths of the line. "
            "Sharper ones are cut off.")
      .property("dash", &PhShapeLayerComponent::dash,
                &PhShapeLayerComponent::setDash)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How long each piece of a dashed line is, in pixels. 0 is one "
            "line. A changing dashOffset has it run.")
      .property("gap", &PhShapeLayerComponent::gap,
                &PhShapeLayerComponent::setGap)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How much is left out between two pieces, in pixels. 0 is one "
            "line.")
      .property("dashOffset", &PhShapeLayerComponent::dashOffset,
                &PhShapeLayerComponent::setDashOffset)
      .property("lineStart", &PhShapeLayerComponent::lineStart,
                &PhShapeLayerComponent::setLineStart)
      .meta(PhMeta::Description,
            "Where the line begins, as a part of its length: 0 to 1.")
      .property("lineEnd", &PhShapeLayerComponent::lineEnd,
                &PhShapeLayerComponent::setLineEnd)
      .meta(PhMeta::Description,
            "Where the line ends, as a part of its length: 0 to 1. Around a "
            "closed outline it may go on past 1.")
      // The mask value carries the outline + fade + persistence; edited via the
      // viewport handles, not a raw inspector row.
      .property("vectorShape", &PhShapeLayerComponent::vectorShape,
                &PhShapeLayerComponent::setVectorShape)
      .meta(PhMeta::EditorVisible, false);
}
