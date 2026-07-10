#include "PhMaskComponent2d.hpp"
#include "PhMaskMaterial2d.hpp"
#include "PhReflection.hpp"
#include "PhShape2d.hpp"

struct PhMaskComponent2d::Impl {
  PhMask2d mask;
  PhMaskMaterial2d material; // holds the fill colour
  PhShape2d shape;           // cached feathered polygon (PosAlpha)
  bool meshDirty = true;
  uint64_t revision = 0;

  void rebuild() {
    PhMaskMesh mesh = mask.buildMesh();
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

PhMaskComponent2d::PhMaskComponent2d() : _impl(std::make_unique<Impl>()) {
  _impl->material.fillColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
}
PhMaskComponent2d::~PhMaskComponent2d() = default;

const PhMask2d &PhMaskComponent2d::mask() const { return _impl->mask; }
PhMask2d PhMaskComponent2d::getMask() const { return _impl->mask; }
void PhMaskComponent2d::setMask(PhMask2d m) {
  _impl->mask = std::move(m);
  _impl->meshDirty = true;
  notifyPropertyChanged("mask");
}

PhColor PhMaskComponent2d::getFillColor() const {
  return _impl->material.fillColor;
}
void PhMaskComponent2d::setFillColor(const PhColor &c) {
  if (_impl->material.fillColor == c)
    return;
  _impl->material.fillColor = c;
  notifyPropertyChanged("fillColor");
}

PhSplineInterpolation PhMaskComponent2d::getInterpolation() const {
  return _impl->mask.interpolation();
}
void PhMaskComponent2d::setInterpolation(PhSplineInterpolation i) {
  _impl->mask.setInterpolation(i);
  _impl->meshDirty = true;
  notifyPropertyChanged("mask");
}

float PhMaskComponent2d::getFadeWidth() const {
  return _impl->mask.fadeWidth();
}
void PhMaskComponent2d::setFadeWidth(float w) {
  _impl->mask.setFadeWidth(w);
  _impl->meshDirty = true;
  notifyPropertyChanged("mask");
}

const PhShape2d *PhMaskComponent2d::shape() const { return &_impl->shape; }
PhMaterial2d *PhMaskComponent2d::material() const { return &_impl->material; }

void PhMaskComponent2d::updateTextures() {
  if (_impl->meshDirty)
    _impl->rebuild();
}

void PhMaskComponent2d::onStart() { _impl->meshDirty = true; }

PH_REGISTRATION {
  PhType<PhMaskComponent2d>("PhMaskComponent2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta("nodePreset", "Mask")
      .type_meta("presetCategory", "2D")
      .type_meta("presetCompanions", "PhRendererComponent2d")
      .property("fillColor", &PhMaskComponent2d::getFillColor,
                &PhMaskComponent2d::setFillColor)
      .property("interpolation", &PhMaskComponent2d::getInterpolation,
                &PhMaskComponent2d::setInterpolation)
      .property_meta("transient", true)
      .property("fadeWidth", &PhMaskComponent2d::getFadeWidth,
                &PhMaskComponent2d::setFadeWidth)
      .property_meta("transient", true)
      .property_meta("min", 0)
      // The mask value carries the outline + fade + persistence; edited via the
      // viewport handles, not a raw inspector row.
      .property("mask", &PhMaskComponent2d::getMask, &PhMaskComponent2d::setMask)
      .property_meta("editorVisible", false);
}
