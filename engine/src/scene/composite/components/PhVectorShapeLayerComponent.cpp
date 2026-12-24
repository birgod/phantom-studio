#include "scene/composite/components/PhVectorShapeLayerComponent.hpp"

#include "core/PhImage.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhDrawing.hpp"
#include "render/PhPaintMesh.hpp"
#include "render/PhShape2d.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhVectorShapeMaterial2d.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

struct PhVectorShapeLayerComponent::Impl {
  PhVectorShape2d mask;
  PhVectorShapeMaterial2d material; // holds the fill colour
  PhImageTextureResource distanceField{PhTextureWrap::ClampToEdge};
  PhShape2d shape; // cached polygon mesh or spline distance-field quad
  bool meshDirty = true;
  uint64_t revision = 0;

  PhDrawing::Pen pen;
  PhVectorShapeMaterial2d lineMaterial;
  PhShape2d line;
  PhVector2f lineSize{0.0f, 0.0f}; // of the layer it was made for
  bool lineDirty = true;

  void outlineChanged() { meshDirty = lineDirty = true; }

  void rebuildLine(const PhVector2f &size) {
    lineSize = size;
    lineDirty = false;
    line.layout = PhVertexLayout2d::PosAlpha;
    line.vertices.clear();
    line.indices.clear();
    ++line.revision;
    if (!(pen.width > 0.0f) || !(size.x() > 0.0f) || !(size.y() > 0.0f))
      return;
    std::vector<PhVector2f> points = mask.contour();
    for (PhVector2f &point : points)
      point = {point.x() * size.x(), point.y() * size.y()};
    pen.closed = mask.closed();
    PhDrawing drawing;
    drawing.line(points, PhColor::White, pen);
    std::vector<float> corners;
    PhPaintMesh mesh(corners, line.indices);
    for (const auto &part : drawing.parts())
      for (const PhDrawing::Mark &piece : *part)
        mesh.line(piece.points, piece.width, piece.widths, piece.flat);
    line.vertices.reserve(corners.size() / 2 * 3);
    for (size_t i = 0; i + 1 < corners.size(); i += 2)
      line.vertices.insert(
          line.vertices.end(),
          {corners[i] / size.x(), corners[i + 1] / size.y(), 1.0f});
  }

  void rebuild() {
    if (mask.fadeWidth() > 0.0f) {
      const PhVectorShapeDistanceField field = mask.buildDistanceField(1024);
      if (!field.empty()) {
        shape.layout = PhVertexLayout2d::PosUV;
        shape.vertices = {
            field.minimum.x(), field.minimum.y(), 0.0f, 0.0f,
            field.maximum.x(), field.minimum.y(), 1.0f, 0.0f,
            field.maximum.x(), field.maximum.y(), 1.0f, 1.0f,
            field.minimum.x(), field.maximum.y(), 0.0f, 1.0f,
        };
        shape.indices = {0, 1, 2, 0, 2, 3};

        auto image = std::make_shared<PhImage>(field.width, field.height,
                                               PhPixelFormat::R8);
        std::memcpy(image->data(), field.alphas.data(), field.alphas.size());
        distanceField.setImage(std::move(image));
        distanceField.prepareGpuResources();
        material.setDistanceFieldTexture(&distanceField);
        shape.revision = ++revision;
        meshDirty = false;
        return;
      }
    }

    material.setDistanceFieldTexture(nullptr);
    PhVectorShapeMesh mesh = mask.buildMesh();
    shape.layout = PhVertexLayout2d::PosAlpha;
    shape.vertices.clear();
    shape.indices.clear();
    if (!mesh.empty()) {
      shape.vertices.reserve(mesh.positions.size() * 3);
      for (size_t i = 0; i < mesh.positions.size(); ++i) {
        shape.vertices.push_back(mesh.positions[i].x());
        shape.vertices.push_back(mesh.positions[i].y());
        shape.vertices.push_back(mesh.alphas[i]);
      }
      shape.indices = mesh.indices;
    }
    shape.revision = ++revision;
    meshDirty = false;
  }
};

PhVectorShapeLayerComponent::PhVectorShapeLayerComponent()
    : _impl(std::make_unique<Impl>()) {
  _impl->material.fillColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  _impl->lineMaterial.fillColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  _impl->pen.width = 0.0f;
}
PhVectorShapeLayerComponent::~PhVectorShapeLayerComponent() = default;

const PhVectorShape2d &PhVectorShapeLayerComponent::vectorShape() const {
  return _impl->mask;
}
void PhVectorShapeLayerComponent::setVectorShape(PhVectorShape2d m) {
  _impl->material.fadeGamma = m.fadeGamma();
  _impl->mask = std::move(m);
  _impl->outlineChanged();
  notifyPropertyChanged("vectorShape");
}

PhColor PhVectorShapeLayerComponent::fillColor() const {
  return _impl->material.fillColor;
}
void PhVectorShapeLayerComponent::setFillColor(const PhColor &c) {
  if (_impl->material.fillColor == c)
    return;
  _impl->material.fillColor = c;
  notifyPropertyChanged("fillColor");
}

PhSplineInterpolation PhVectorShapeLayerComponent::interpolation() const {
  return _impl->mask.interpolation();
}
void PhVectorShapeLayerComponent::setInterpolation(PhSplineInterpolation i) {
  _impl->mask.setInterpolation(i);
  _impl->outlineChanged();
  notifyPropertyChanged("vectorShape");
}

float PhVectorShapeLayerComponent::fadeWidth() const {
  return _impl->mask.fadeWidth();
}
void PhVectorShapeLayerComponent::setFadeWidth(float w) {
  _impl->mask.setFadeWidth(w);
  _impl->meshDirty = true;
  notifyPropertyChanged("vectorShape");
}

float PhVectorShapeLayerComponent::fadeGamma() const {
  return _impl->mask.fadeGamma();
}
void PhVectorShapeLayerComponent::setFadeGamma(float gamma) {
  _impl->mask.setFadeGamma(gamma);
  _impl->material.fadeGamma = _impl->mask.fadeGamma();
  notifyPropertyChanged("vectorShape");
}

bool PhVectorShapeLayerComponent::closed() const {
  return _impl->mask.closed();
}
void PhVectorShapeLayerComponent::setClosed(bool closed) {
  if (_impl->mask.closed() == closed)
    return;
  _impl->mask.setClosed(closed);
  _impl->outlineChanged();
  notifyPropertyChanged("vectorShape");
}

PhColor PhVectorShapeLayerComponent::lineColor() const {
  return _impl->lineMaterial.fillColor;
}
void PhVectorShapeLayerComponent::setLineColor(const PhColor &c) {
  if (_impl->lineMaterial.fillColor == c)
    return;
  _impl->lineMaterial.fillColor = c;
  notifyPropertyChanged("lineColor");
}

void PhVectorShapeLayerComponent::setLine(float &field, float value,
                                          const char *name) {
  if (field == value || !std::isfinite(value))
    return;
  field = value;
  _impl->lineDirty = true;
  notifyPropertyChanged(name);
}
float PhVectorShapeLayerComponent::lineWidth() const {
  return _impl->pen.width;
}
void PhVectorShapeLayerComponent::setLineWidth(float width) {
  setLine(_impl->pen.width, std::max(width, 0.0f), "lineWidth");
}
float PhVectorShapeLayerComponent::dash() const { return _impl->pen.dash; }
void PhVectorShapeLayerComponent::setDash(float length) {
  setLine(_impl->pen.dash, std::max(length, 0.0f), "dash");
}
float PhVectorShapeLayerComponent::gap() const { return _impl->pen.gap; }
void PhVectorShapeLayerComponent::setGap(float length) {
  setLine(_impl->pen.gap, std::max(length, 0.0f), "gap");
}
float PhVectorShapeLayerComponent::dashOffset() const {
  return _impl->pen.dashOffset;
}
void PhVectorShapeLayerComponent::setDashOffset(float length) {
  setLine(_impl->pen.dashOffset, length, "dashOffset");
}
float PhVectorShapeLayerComponent::lineStart() const { return _impl->pen.from; }
void PhVectorShapeLayerComponent::setLineStart(float at) {
  setLine(_impl->pen.from, at, "lineStart");
}
float PhVectorShapeLayerComponent::lineEnd() const { return _impl->pen.to; }
void PhVectorShapeLayerComponent::setLineEnd(float at) {
  setLine(_impl->pen.to, at, "lineEnd");
}

PhVector2f PhVectorShapeLayerComponent::preferredLayerSize() const {
  for (const PhLayer *n = layer(); n; n = n->parent())
    if (n->getComponent<PhCanvasLayerComponent>())
      return n->size();
  return {0.0f, 0.0f};
}

const PhShape2d *PhVectorShapeLayerComponent::shape() const {
  return &_impl->shape;
}
PhShapeProvider2d::Overlay PhVectorShapeLayerComponent::overlay() const {
  if (_impl->line.empty())
    return {};
  return {&_impl->line, &_impl->lineMaterial};
}
PhMaterial2d *PhVectorShapeLayerComponent::material() const {
  return &_impl->material;
}

void PhVectorShapeLayerComponent::onUpdateContent() {
  if (_impl->meshDirty)
    _impl->rebuild();
  const PhVector2f size = layer() ? layer()->size() : PhVector2f{0.0f, 0.0f};
  if (_impl->lineDirty || _impl->lineSize != size)
    _impl->rebuildLine(size);
}

void PhVectorShapeLayerComponent::onStart() { _impl->outlineChanged(); }

PH_REGISTRATION {
  PhType<PhVectorShapeLayerComponent>("VectorShapeLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Vector Shape")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .typeMeta(
          PhMeta::ExclusiveRoles,
          phExclusiveRoles(PhShapeProvider2d::Role, PhMaterialProvider2d::Role))
      .typeMeta(PhMeta::EditComponent, "VectorShapeEditLayerComponent")
      .property("fillColor", &PhVectorShapeLayerComponent::fillColor,
                &PhVectorShapeLayerComponent::setFillColor)
      .property("interpolation", &PhVectorShapeLayerComponent::interpolation,
                &PhVectorShapeLayerComponent::setInterpolation)
      .meta(PhMeta::Transient)
      .property("fadeWidth", &PhVectorShapeLayerComponent::fadeWidth,
                &PhVectorShapeLayerComponent::setFadeWidth)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .property("fadeGamma", &PhVectorShapeLayerComponent::fadeGamma,
                &PhVectorShapeLayerComponent::setFadeGamma)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0.01)
      .property("closed", &PhVectorShapeLayerComponent::closed,
                &PhVectorShapeLayerComponent::setClosed)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Without it this is a line from the first point to the last, and "
            "nothing is filled.")
      .property("lineWidth", &PhVectorShapeLayerComponent::lineWidth,
                &PhVectorShapeLayerComponent::setLineWidth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Of a line along the outline, in pixels of the layer. 0 is none.")
      .property("lineColor", &PhVectorShapeLayerComponent::lineColor,
                &PhVectorShapeLayerComponent::setLineColor)
      .property("dash", &PhVectorShapeLayerComponent::dash,
                &PhVectorShapeLayerComponent::setDash)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How long each piece of a dashed line is, in pixels. 0 is one "
            "line. A changing dashOffset has it run.")
      .property("gap", &PhVectorShapeLayerComponent::gap,
                &PhVectorShapeLayerComponent::setGap)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How much is left out between two pieces, in pixels. 0 is one "
            "line.")
      .property("dashOffset", &PhVectorShapeLayerComponent::dashOffset,
                &PhVectorShapeLayerComponent::setDashOffset)
      .property("lineStart", &PhVectorShapeLayerComponent::lineStart,
                &PhVectorShapeLayerComponent::setLineStart)
      .meta(PhMeta::Description,
            "Where the line begins, as a part of its length: 0 to 1.")
      .property("lineEnd", &PhVectorShapeLayerComponent::lineEnd,
                &PhVectorShapeLayerComponent::setLineEnd)
      .meta(PhMeta::Description,
            "Where the line ends, as a part of its length: 0 to 1. Around a "
            "closed outline it may go on past 1.")
      // The mask value carries the outline + fade + persistence; edited via the
      // viewport handles, not a raw inspector row.
      .property("vectorShape", &PhVectorShapeLayerComponent::vectorShape,
                &PhVectorShapeLayerComponent::setVectorShape)
      .meta(PhMeta::EditorVisible, false);
}
