#include "scene/composite/components/PhShapeParts.hpp"

#include "core/PhImage.hpp"
#include "render/PhVectorCanvas2d.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <iterator>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace {

// How far a curve may be off, in pixels of the layer.
constexpr float kTolerance = 0.02f;

PhVectorTransform scaling(const PhVector2f &by) {
  return {by.x(), 0.0f, 0.0f, by.y(), 0.0f, 0.0f};
}
bool hasArea(const PhVector2f &size) {
  return size.x() > 0.0f && size.y() > 0.0f;
}

// Of outlines in pixels, in the layer's (0, 0)-(1, 1).
void mesh(PhShape2d &into, std::span<const PhOutlines::Outline> of,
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

PhVectorCanvas2d::Paint paintOf(const PhShapePaint &paint,
                                const PhShapeProvider2d::Look &look) {
  PhVectorCanvas2d::Paint made(paint.material.tinted(look.tint));
  made.opacity = look.opacity;
  made.blend = look.blend;
  return made;
}

} // namespace

// ── The outline ──────────────────────────────────────────────────────────────

void PhShapeOutline::set(PhVectorPath path, bool inside) {
  static std::atomic<uint64_t> last{0};
  _revision = ++last;
  _path = std::move(path);
  _inside = inside;
  _curved = std::ranges::find(_path.steps, PhVectorPath::Step::Cubic) !=
            _path.steps.end();
}

void PhShapeOutline::setEdge(const PhVectorShape2d &fade, bool soft) {
  _coverage = nullptr;
  if (!soft || !_inside || !(fade.fadeWidth() > 0.0f))
    return;
  std::vector<PhOutlines::Outline> rings;
  for (auto &way : _path.lines(PhVectorTransforms::kIdentity, 2e-4f))
    rings.push_back(std::move(way.points));
  const PhVectorShapeDistanceField field =
      PhVectorShapeDistanceField::of(rings, fade.fadeWidth(), 1024);
  if (field.empty())
    return;
  const PhVector2f &least = field.minimum, &most = field.maximum;
  _covered.layout = PhVertexLayout2d::PosUV;
  _covered.vertices = {
      least.x(), least.y(), 0.0f, 0.0f, most.x(),  least.y(), 1.0f, 0.0f,
      most.x(),  most.y(),  1.0f, 1.0f, least.x(), most.y(),  0.0f, 1.0f,
  };
  _covered.indices = {0, 1, 2, 0, 2, 3};
  ++_covered.revision;
  _places = {most.x() - least.x(), 0.0f,      0.0f,
             most.y() - least.y(), least.x(), least.y()};
  auto image =
      std::make_shared<PhImage>(field.width, field.height, PhPixelFormat::R8);
  std::memcpy(image->data(), field.alphas.data(), field.alphas.size());
  _picture.setImage(std::move(image));
  _picture.prepareGpuResources();
  _coverage = &_picture;
}

// ── The paint ────────────────────────────────────────────────────────────────

PhShapePaint::Ends PhShapePaint::usualEnds(Fill fill) {
  if (fill == Fill::Radial) // from the middle out
    return {{0.5f, 0.5f}, {1.0f, 0.5f}};
  if (fill == Fill::Angular) // from the top on, as a clock
    return {{0.5f, 0.5f}, {0.5f, 1.0f}};
  return {{0.0f, 0.5f}, {1.0f, 0.5f}};
}

bool PhShapePaint::setFill(Fill fill) {
  if (_fill == fill)
    return false;
  const Ends before = usualEnds(_fill);
  if (_ends.start == before.start && _ends.end == before.end)
    _ends = usualEnds(fill);
  _fill = fill;
  return _changed = true;
}
bool PhShapePaint::setColor(const PhColor &color) {
  if (material.fillColor == color)
    return false;
  material.fillColor = color;
  return true;
}
bool PhShapePaint::setOpacity(float opacity) {
  if (!std::isfinite(opacity))
    return false;
  opacity = std::clamp(opacity, 0.0f, 1.0f);
  if (material.opacity == opacity)
    return false;
  material.opacity = opacity;
  return true;
}
bool PhShapePaint::setGradient(const PhGradient &gradient) {
  if (_gradient == gradient)
    return false;
  _gradient = gradient;
  return _changed = true;
}
bool PhShapePaint::setPlace(PhVector2f &place, const PhVector2f &at) {
  if (place == at || !std::isfinite(at.x()) || !std::isfinite(at.y()))
    return false;
  place = at;
  return _changed = true;
}
bool PhShapePaint::setAspect(float aspect) {
  if (!std::isfinite(aspect))
    return false;
  aspect = std::max(aspect, 0.001f);
  if (_aspect == aspect)
    return false;
  _aspect = aspect;
  return _changed = true;
}
bool PhShapePaint::setSpread(Spread spread) {
  if (_spread == spread)
    return false;
  _spread = spread;
  return _changed = true;
}
bool PhShapePaint::setOffset(float offset) {
  if (_offset == offset || !std::isfinite(offset))
    return false;
  _offset = offset;
  return _changed = true;
}

void PhShapePaint::update(const PhVector2f &size) {
  if (!_changed && (!hasGradient() || _size == size))
    return;
  _changed = false;
  _size = size;
  PhVectorPaint &paint = material.paint;
  paint.stops.clear();
  if (!hasGradient()) {
    paint.kind = PhVectorPaint::Kind::Solid;
    return;
  }
  paint.kind = _fill == Fill::Linear   ? PhVectorPaint::Kind::Linear
               : _fill == Fill::Radial ? PhVectorPaint::Kind::Radial
                                       : PhVectorPaint::Kind::Angular;
  paint.spread = _spread;
  paint.offset = _offset;
  paint.focal = _focus;
  for (const PhGradientStop &stop : _gradient.stops())
    paint.stops.push_back({stop.position, stop.color});
  if (paint.stops.empty())
    paint.stops.push_back({0.0f, PhColor::White});
  // Along the way it goes and across it, in pixels.
  const PhVector2f in = hasArea(size) ? size : PhVector2f(1.0f, 1.0f);
  const PhVector2f from(_ends.start.x() * in.x(), _ends.start.y() * in.y());
  PhVector2f way(_ends.end.x() * in.x() - from.x(),
                 _ends.end.y() * in.y() - from.y());
  if (way.norm() < 1e-3f)
    way = {1e-3f, 0.0f};
  const PhVector2f along(way * (1.0f / way.squaredNorm()));
  // To the left of the way, and to the right for one that goes as a clock.
  PhVector2f side(-along.y(), along.x());
  if (isRound())
    side = side * ((_fill == Fill::Angular ? -1.0f : 1.0f) / _aspect);
  paint.toGradient = PhVectorTransforms::joined(
      scaling(in), {along.x(), side.x(), along.y(), side.y(), -from.dot(along),
                    -from.dot(side)});
}

// ── A fill ───────────────────────────────────────────────────────────────────

void PhShapeFillPart::update(const PhShapeOutline &outline) {
  paint.update(outline.size());
  PhTextureResource *coverage = isSeen(outline) ? outline.coverage() : nullptr;
  paint.material.setDistanceFieldTexture(coverage);
  paint.material.toShape =
      coverage ? outline.places() : PhVectorTransforms::kIdentity;
  paint.material.fadeGamma = outline.fadeGamma;
  const PhVector2f &size = outline.size();
  // Curves that were cut for a much smaller one would show it.
  if (_revision != outline.revision() ||
      (outline.isCurved() &&
       (size.x() > _meshedFor.x() * 1.5f || size.y() > _meshedFor.y() * 1.5f)))
    _meshed = false;
  _revision = outline.revision();
}

const PhShape2d *PhShapeFillPart::shape(const PhShapeOutline &outline) {
  static const PhShape2d nothing;
  if (_revision != outline.revision() || !isSeen(outline))
    return &nothing;
  if (paint.material.textureResource())
    return &outline.covered();
  const bool withPlaces = paint.hasGradient();
  if (!_meshed || (_mesh.layout == PhVertexLayout2d::PosUV) != withPlaces) {
    _meshed = true;
    _meshedFor =
        hasArea(outline.size()) ? outline.size() : PhVector2f(1000.0f, 1000.0f);
    std::vector<PhOutlines::Outline> rings;
    for (auto &way : outline.path().lines(scaling(_meshedFor), kTolerance))
      rings.push_back(std::move(way.points));
    mesh(_mesh, rings, _meshedFor, withPlaces);
  }
  return &_mesh;
}

void PhShapeFillPart::draw(PhVectorCanvas2d &canvas,
                           const PhShapeOutline &outline,
                           const PhVectorTransform &places,
                           const PhShapeProvider2d::Look &look) const {
  if (_revision == outline.revision() && isSeen(outline) &&
      paint.opacity() > 0.0f)
    canvas.fill(outline.path(), places, paintOf(paint, look));
}

// ── A line ───────────────────────────────────────────────────────────────────

bool PhShapeLinePart::update(const PhShapeOutline &outline) {
  paint.update(outline.size());
  if (!_changed && isOf(outline))
    return false;
  _changed = false;
  _meshed = false;
  _revision = outline.revision();
  _size = outline.size();
  cut(outline);
  return isSeen();
}

void PhShapeLinePart::cut(const PhShapeOutline &outline) {
  _pieces = {};
  if (!(_pen.width > 0.0f) || !hasArea(_size))
    return;
  // All of it stays a curve: that is less to draw than its pieces.
  const bool dashed = _pen.dash > 0.0f && _pen.gap > 0.0f;
  if (!dashed && _pen.from == 0.0f && _pen.to == 1.0f) {
    _pieces[0] = outline.path();
    for (PhVector2f &point : _pieces[0].points)
      point = {point.x() * _size.x(), point.y() * _size.y()};
    return;
  }
  PhDrawing drawing;
  for (const PhVectorPath::Line &way :
       outline.path().lines(scaling(_size), 2.0f * kTolerance)) {
    _pen.closed = way.closed;
    drawing.line(way.points, PhColor::White, _pen);
  }
  for (const auto &part : drawing.parts())
    for (const PhDrawing::Mark &piece : *part) {
      PhVectorPath &into = _pieces[piece.flat ? 1 : 0];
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

// How a piece of the line is drawn, whichever way.
PhVectorPen PhShapeLinePart::penOf(bool flat) const {
  using End = PhOutlines::Pen::Cap;
  PhVectorPen how;
  how.width = _pen.width;
  how.join = _join;
  how.miterLimit = _miterLimit;
  how.tolerance = kTolerance;
  how.cap = _cap == Cap::Round                               ? End::Round
            : _cap == Cap::Square                            ? End::Square
            : _cap == Cap::Flat || flat || _pen.width < 2.0f ? End::Butt
                                                             : End::Round;
  return how;
}

const PhShape2d *PhShapeLinePart::shape(const PhShapeOutline &outline) {
  static const PhShape2d nothing;
  if (!isOf(outline) || !isSeen())
    return &nothing;
  const bool withPlaces = paint.hasGradient();
  if (!_meshed || (_mesh.layout == PhVertexLayout2d::PosUV) != withPlaces) {
    _meshed = true;
    std::vector<PhOutlines::Outline> all;
    for (size_t flat = 0; flat < _pieces.size(); ++flat)
      for (const PhVectorPath::Line &piece :
           _pieces[flat].lines(PhVectorTransforms::kIdentity, kTolerance))
        std::ranges::move(
            PhOutlines::stroke(piece.points, piece.closed, penOf(flat == 1)),
            std::back_inserter(all));
    mesh(_mesh, all, _size, withPlaces);
  }
  return &_mesh;
}

void PhShapeLinePart::draw(PhVectorCanvas2d &canvas,
                           const PhShapeOutline &outline,
                           const PhVectorTransform &places,
                           const PhShapeProvider2d::Look &look) const {
  if (!isOf(outline) || !isSeen() || !hasArea(_size))
    return;
  // Its pieces are in pixels, and a gradient in the layer's places.
  const PhVectorTransform toLayer =
      scaling({1.0f / _size.x(), 1.0f / _size.y()});
  PhVectorCanvas2d::Paint how = paintOf(paint, look);
  how.toGradient = PhVectorTransforms::joined(toLayer, how.toGradient);
  for (size_t flat = 0; flat < _pieces.size(); ++flat)
    if (!_pieces[flat].steps.empty())
      canvas.stroke(_pieces[flat], PhVectorTransforms::joined(toLayer, places),
                    penOf(flat == 1), how);
}
