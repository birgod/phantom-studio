#include "PhVectorShapeComponent2d.hpp"
#include "PhCanvasComponent2d.hpp"
#include "PhComponentRules.hpp"
#include "PhImage.hpp"
#include "PhImageTextureResource.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhShape2d.hpp"
#include "PhVectorShapeMaterial2d.hpp"
#include <cstring>

struct PhVectorShapeComponent2d::Impl {
  PhVectorShape2d mask;
  PhVectorShapeMaterial2d material; // holds the fill colour
  PhImageTextureResource distanceField;
  PhShape2d shape; // cached polygon mesh or spline distance-field quad
  bool meshDirty = true;
  uint64_t revision = 0;

  Impl() {
    distanceField.setMinFilter(PhTextureResource::FilterMode::Linear);
    distanceField.setMagFilter(PhTextureResource::FilterMode::Linear);
    distanceField.setWrapU(PhTextureResource::WrapMode::ClampToEdge);
    distanceField.setWrapV(PhTextureResource::WrapMode::ClampToEdge);
  }

  void rebuild() {
    if (mask.interpolation() != PhSplineInterpolation::Linear &&
        mask.fadeWidth() > 0.0f) {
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

PhVectorShapeComponent2d::PhVectorShapeComponent2d()
    : _impl(std::make_unique<Impl>()) {
  _impl->material.fillColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
}
PhVectorShapeComponent2d::~PhVectorShapeComponent2d() = default;

const PhVectorShape2d &PhVectorShapeComponent2d::vectorShape() const {
  return _impl->mask;
}
PhVectorShape2d PhVectorShapeComponent2d::getVectorShape() const {
  return _impl->mask;
}
void PhVectorShapeComponent2d::setVectorShape(PhVectorShape2d m) {
  _impl->material.fadeGamma = m.fadeGamma();
  _impl->mask = std::move(m);
  _impl->meshDirty = true;
  notifyPropertyChanged("vectorShape");
}

PhColor PhVectorShapeComponent2d::getFillColor() const {
  return _impl->material.fillColor;
}
void PhVectorShapeComponent2d::setFillColor(const PhColor &c) {
  if (_impl->material.fillColor == c)
    return;
  _impl->material.fillColor = c;
  notifyPropertyChanged("fillColor");
}

PhSplineInterpolation PhVectorShapeComponent2d::getInterpolation() const {
  return _impl->mask.interpolation();
}
void PhVectorShapeComponent2d::setInterpolation(PhSplineInterpolation i) {
  _impl->mask.setInterpolation(i);
  _impl->meshDirty = true;
  notifyPropertyChanged("vectorShape");
}

float PhVectorShapeComponent2d::getFadeWidth() const {
  return _impl->mask.fadeWidth();
}
void PhVectorShapeComponent2d::setFadeWidth(float w) {
  _impl->mask.setFadeWidth(w);
  _impl->meshDirty = true;
  notifyPropertyChanged("vectorShape");
}

float PhVectorShapeComponent2d::getFadeGamma() const {
  return _impl->mask.fadeGamma();
}
void PhVectorShapeComponent2d::setFadeGamma(float gamma) {
  _impl->mask.setFadeGamma(gamma);
  _impl->material.fadeGamma = _impl->mask.fadeGamma();
  notifyPropertyChanged("vectorShape");
}

PhVector2f PhVectorShapeComponent2d::preferredNodeSize() const {
  for (const PhNode2d *n = getNode(); n; n = n->getParent())
    if (n->getComponent<PhCanvasComponent2d>())
      return n->size();
  return {0.0f, 0.0f};
}

const PhShape2d *PhVectorShapeComponent2d::shape() const {
  return &_impl->shape;
}
PhMaterial2d *PhVectorShapeComponent2d::material() const {
  return &_impl->material;
}

void PhVectorShapeComponent2d::onUpdateContent() {
  if (_impl->meshDirty)
    _impl->rebuild();
}

void PhVectorShapeComponent2d::onStart() { _impl->meshDirty = true; }

PH_REGISTRATION {
  PhType<PhVectorShapeComponent2d>("VectorShapeComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Vector Shape")
      .type_meta(PhMeta::PresetCategory, "2D")
      .type_meta(PhMeta::PresetCompanions, "RendererComponent2d")
      .type_meta(
          PhMeta::ExclusiveRoles,
          phExclusiveRoles(PhShapeProvider2d::Role, PhMaterialProvider2d::Role))
      .type_meta(PhMeta::EditComponent, "VectorShapeEditComponent2d")
      .property("fillColor", &PhVectorShapeComponent2d::getFillColor,
                &PhVectorShapeComponent2d::setFillColor)
      .property("interpolation", &PhVectorShapeComponent2d::getInterpolation,
                &PhVectorShapeComponent2d::setInterpolation)
      .meta(PhMeta::Transient, true)
      .property("fadeWidth", &PhVectorShapeComponent2d::getFadeWidth,
                &PhVectorShapeComponent2d::setFadeWidth)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .property("fadeGamma", &PhVectorShapeComponent2d::getFadeGamma,
                &PhVectorShapeComponent2d::setFadeGamma)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0.01f)
      // The mask value carries the outline + fade + persistence; edited via the
      // viewport handles, not a raw inspector row.
      .property("vectorShape", &PhVectorShapeComponent2d::getVectorShape,
                &PhVectorShapeComponent2d::setVectorShape)
      .meta(PhMeta::EditorVisible, false);
}
