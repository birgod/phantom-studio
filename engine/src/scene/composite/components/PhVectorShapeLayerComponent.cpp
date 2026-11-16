#include "scene/composite/components/PhVectorShapeLayerComponent.hpp"

#include "core/PhImage.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhShape2d.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhVectorShapeMaterial2d.hpp"

#include <cstring>

struct PhVectorShapeLayerComponent::Impl {
  PhVectorShape2d mask;
  PhVectorShapeMaterial2d material; // holds the fill colour
  PhImageTextureResource distanceField{PhTextureWrap::ClampToEdge};
  PhShape2d shape; // cached polygon mesh or spline distance-field quad
  bool meshDirty = true;
  uint64_t revision = 0;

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
}
PhVectorShapeLayerComponent::~PhVectorShapeLayerComponent() = default;

const PhVectorShape2d &PhVectorShapeLayerComponent::vectorShape() const {
  return _impl->mask;
}
PhVectorShape2d PhVectorShapeLayerComponent::getVectorShape() const {
  return _impl->mask;
}
void PhVectorShapeLayerComponent::setVectorShape(PhVectorShape2d m) {
  _impl->material.fadeGamma = m.fadeGamma();
  _impl->mask = std::move(m);
  _impl->meshDirty = true;
  notifyPropertyChanged("vectorShape");
}

PhColor PhVectorShapeLayerComponent::getFillColor() const {
  return _impl->material.fillColor;
}
void PhVectorShapeLayerComponent::setFillColor(const PhColor &c) {
  if (_impl->material.fillColor == c)
    return;
  _impl->material.fillColor = c;
  notifyPropertyChanged("fillColor");
}

PhSplineInterpolation PhVectorShapeLayerComponent::getInterpolation() const {
  return _impl->mask.interpolation();
}
void PhVectorShapeLayerComponent::setInterpolation(PhSplineInterpolation i) {
  _impl->mask.setInterpolation(i);
  _impl->meshDirty = true;
  notifyPropertyChanged("vectorShape");
}

float PhVectorShapeLayerComponent::getFadeWidth() const {
  return _impl->mask.fadeWidth();
}
void PhVectorShapeLayerComponent::setFadeWidth(float w) {
  _impl->mask.setFadeWidth(w);
  _impl->meshDirty = true;
  notifyPropertyChanged("vectorShape");
}

float PhVectorShapeLayerComponent::getFadeGamma() const {
  return _impl->mask.fadeGamma();
}
void PhVectorShapeLayerComponent::setFadeGamma(float gamma) {
  _impl->mask.setFadeGamma(gamma);
  _impl->material.fadeGamma = _impl->mask.fadeGamma();
  notifyPropertyChanged("vectorShape");
}

PhVector2f PhVectorShapeLayerComponent::preferredLayerSize() const {
  for (const PhLayer *n = getLayer(); n; n = n->getParent())
    if (n->getComponent<PhCanvasLayerComponent>())
      return n->size();
  return {0.0f, 0.0f};
}

const PhShape2d *PhVectorShapeLayerComponent::shape() const {
  return &_impl->shape;
}
PhMaterial2d *PhVectorShapeLayerComponent::material() const {
  return &_impl->material;
}

void PhVectorShapeLayerComponent::onUpdateContent() {
  if (_impl->meshDirty)
    _impl->rebuild();
}

void PhVectorShapeLayerComponent::onStart() { _impl->meshDirty = true; }

PH_REGISTRATION {
  PhType<PhVectorShapeLayerComponent>("VectorShapeLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base_class<PhLayerComponent>()
      .type_meta(PhMeta::NodePreset, "Vector Shape")
      .type_meta(PhMeta::PresetCategory, "Composite")
      .type_meta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .type_meta(
          PhMeta::ExclusiveRoles,
          phExclusiveRoles(PhShapeProvider2d::Role, PhMaterialProvider2d::Role))
      .type_meta(PhMeta::EditComponent, "VectorShapeEditLayerComponent")
      .property("fillColor", &PhVectorShapeLayerComponent::getFillColor,
                &PhVectorShapeLayerComponent::setFillColor)
      .property("interpolation", &PhVectorShapeLayerComponent::getInterpolation,
                &PhVectorShapeLayerComponent::setInterpolation)
      .meta(PhMeta::Transient, true)
      .property("fadeWidth", &PhVectorShapeLayerComponent::getFadeWidth,
                &PhVectorShapeLayerComponent::setFadeWidth)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .property("fadeGamma", &PhVectorShapeLayerComponent::getFadeGamma,
                &PhVectorShapeLayerComponent::setFadeGamma)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0.01f)
      // The mask value carries the outline + fade + persistence; edited via the
      // viewport handles, not a raw inspector row.
      .property("vectorShape", &PhVectorShapeLayerComponent::getVectorShape,
                &PhVectorShapeLayerComponent::setVectorShape)
      .meta(PhMeta::EditorVisible, false);
}
