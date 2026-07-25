#include "PhPrimitiveMeshResources.hpp"
#include "PhMesh3d.hpp"
#include "PhPrimitiveMesh3d.hpp"
#include "PhReflection.hpp"
#include <algorithm>

namespace {

float clampSize(float v) { return std::max(0.0f, v); }
PhVector3f clampSize(const PhVector3f &v) {
  return {clampSize(v.x()), clampSize(v.y()), clampSize(v.z())};
}
PhVector2f clampSize(const PhVector2f &v) {
  return {clampSize(v.x()), clampSize(v.y())};
}
int clampSegments(int v) { return std::max(3, v); }
int clampRings(int v) { return std::max(1, v); }

} // namespace

// --- Box ---

PhVector3f PhBoxMesh3dResource::getSize() const { return _size; }
void PhBoxMesh3dResource::setSize(const PhVector3f &size) {
  PhVector3f v = clampSize(size);
  if (_size == v)
    return;
  _size = v;
  regenerate();
  notifyPropertyChanged("size");
}
std::shared_ptr<PhMesh3d> PhBoxMesh3dResource::buildGeometry() const {
  return PhPrimitiveMesh3d::makeBoxGeometry(_size.x(), _size.y(), _size.z());
}

// --- Plane ---

PhVector2f PhPlaneMesh3dResource::getSize() const { return _size; }
void PhPlaneMesh3dResource::setSize(const PhVector2f &size) {
  PhVector2f v = clampSize(size);
  if (_size == v)
    return;
  _size = v;
  regenerate();
  notifyPropertyChanged("size");
}
std::shared_ptr<PhMesh3d> PhPlaneMesh3dResource::buildGeometry() const {
  return PhPrimitiveMesh3d::makePlaneGeometry(_size.x(), _size.y());
}

// --- Sphere ---

float PhSphereMesh3dResource::getRadius() const { return _radius; }
void PhSphereMesh3dResource::setRadius(float radius) {
  float v = clampSize(radius);
  if (_radius == v)
    return;
  _radius = v;
  regenerate();
  notifyPropertyChanged("radius");
}
int PhSphereMesh3dResource::getSegments() const { return _segments; }
void PhSphereMesh3dResource::setSegments(int segments) {
  int v = clampSegments(segments);
  if (_segments == v)
    return;
  _segments = v;
  regenerate();
  notifyPropertyChanged("segments");
}
int PhSphereMesh3dResource::getRings() const { return _rings; }
void PhSphereMesh3dResource::setRings(int rings) {
  int v = clampRings(rings);
  if (_rings == v)
    return;
  _rings = v;
  regenerate();
  notifyPropertyChanged("rings");
}
std::shared_ptr<PhMesh3d> PhSphereMesh3dResource::buildGeometry() const {
  return PhPrimitiveMesh3d::makeSphereGeometry(_radius, _segments, _rings);
}

// --- Cylinder ---

float PhCylinderMesh3dResource::getRadius() const { return _radius; }
void PhCylinderMesh3dResource::setRadius(float radius) {
  float v = clampSize(radius);
  if (_radius == v)
    return;
  _radius = v;
  regenerate();
  notifyPropertyChanged("radius");
}
float PhCylinderMesh3dResource::getHeight() const { return _height; }
void PhCylinderMesh3dResource::setHeight(float height) {
  float v = clampSize(height);
  if (_height == v)
    return;
  _height = v;
  regenerate();
  notifyPropertyChanged("height");
}
int PhCylinderMesh3dResource::getSegments() const { return _segments; }
void PhCylinderMesh3dResource::setSegments(int segments) {
  int v = clampSegments(segments);
  if (_segments == v)
    return;
  _segments = v;
  regenerate();
  notifyPropertyChanged("segments");
}
std::shared_ptr<PhMesh3d> PhCylinderMesh3dResource::buildGeometry() const {
  return PhPrimitiveMesh3d::makeCylinderGeometry(_radius, _height, _segments);
}

// --- Cone ---

float PhConeMesh3dResource::getRadius() const { return _radius; }
void PhConeMesh3dResource::setRadius(float radius) {
  float v = clampSize(radius);
  if (_radius == v)
    return;
  _radius = v;
  regenerate();
  notifyPropertyChanged("radius");
}
float PhConeMesh3dResource::getHeight() const { return _height; }
void PhConeMesh3dResource::setHeight(float height) {
  float v = clampSize(height);
  if (_height == v)
    return;
  _height = v;
  regenerate();
  notifyPropertyChanged("height");
}
int PhConeMesh3dResource::getSegments() const { return _segments; }
void PhConeMesh3dResource::setSegments(int segments) {
  int v = clampSegments(segments);
  if (_segments == v)
    return;
  _segments = v;
  regenerate();
  notifyPropertyChanged("segments");
}
std::shared_ptr<PhMesh3d> PhConeMesh3dResource::buildGeometry() const {
  return PhPrimitiveMesh3d::makeConeGeometry(_radius, _height, _segments);
}

// --- Torus ---

float PhTorusMesh3dResource::getRadius() const { return _radius; }
void PhTorusMesh3dResource::setRadius(float radius) {
  float v = clampSize(radius);
  if (_radius == v)
    return;
  _radius = v;
  regenerate();
  notifyPropertyChanged("radius");
}
float PhTorusMesh3dResource::getTubeRadius() const { return _tubeRadius; }
void PhTorusMesh3dResource::setTubeRadius(float tubeRadius) {
  float v = clampSize(tubeRadius);
  if (_tubeRadius == v)
    return;
  _tubeRadius = v;
  regenerate();
  notifyPropertyChanged("tubeRadius");
}
int PhTorusMesh3dResource::getSegments() const { return _segments; }
void PhTorusMesh3dResource::setSegments(int segments) {
  int v = clampSegments(segments);
  if (_segments == v)
    return;
  _segments = v;
  regenerate();
  notifyPropertyChanged("segments");
}
int PhTorusMesh3dResource::getRings() const { return _rings; }
void PhTorusMesh3dResource::setRings(int rings) {
  int v = clampSegments(rings); // torus rings sweep the tube; keep >= 3
  if (_rings == v)
    return;
  _rings = v;
  regenerate();
  notifyPropertyChanged("rings");
}
std::shared_ptr<PhMesh3d> PhTorusMesh3dResource::buildGeometry() const {
  return PhPrimitiveMesh3d::makeTorusGeometry(_radius, _tubeRadius, _segments,
                                              _rings);
}

// --- Capsule ---

float PhCapsuleMesh3dResource::getRadius() const { return _radius; }
void PhCapsuleMesh3dResource::setRadius(float radius) {
  float v = clampSize(radius);
  if (_radius == v)
    return;
  _radius = v;
  regenerate();
  notifyPropertyChanged("radius");
}
float PhCapsuleMesh3dResource::getHeight() const { return _height; }
void PhCapsuleMesh3dResource::setHeight(float height) {
  float v = clampSize(height);
  if (_height == v)
    return;
  _height = v;
  regenerate();
  notifyPropertyChanged("height");
}
int PhCapsuleMesh3dResource::getSegments() const { return _segments; }
void PhCapsuleMesh3dResource::setSegments(int segments) {
  int v = clampSegments(segments);
  if (_segments == v)
    return;
  _segments = v;
  regenerate();
  notifyPropertyChanged("segments");
}
int PhCapsuleMesh3dResource::getRings() const { return _rings; }
void PhCapsuleMesh3dResource::setRings(int rings) {
  int v = clampRings(rings);
  if (_rings == v)
    return;
  _rings = v;
  regenerate();
  notifyPropertyChanged("rings");
}
std::shared_ptr<PhMesh3d> PhCapsuleMesh3dResource::buildGeometry() const {
  return PhPrimitiveMesh3d::makeCapsuleGeometry(_radius, _height, _segments,
                                                _rings);
}

// --- Ellipsoid ---

PhVector3f PhEllipsoidMesh3dResource::getSize() const { return _size; }
void PhEllipsoidMesh3dResource::setSize(const PhVector3f &size) {
  PhVector3f v = clampSize(size);
  if (_size == v)
    return;
  _size = v;
  regenerate();
  notifyPropertyChanged("size");
}
int PhEllipsoidMesh3dResource::getSegments() const { return _segments; }
void PhEllipsoidMesh3dResource::setSegments(int segments) {
  int v = clampSegments(segments);
  if (_segments == v)
    return;
  _segments = v;
  regenerate();
  notifyPropertyChanged("segments");
}
int PhEllipsoidMesh3dResource::getRings() const { return _rings; }
void PhEllipsoidMesh3dResource::setRings(int rings) {
  int v = clampRings(rings);
  if (_rings == v)
    return;
  _rings = v;
  regenerate();
  notifyPropertyChanged("rings");
}
std::shared_ptr<PhMesh3d> PhEllipsoidMesh3dResource::buildGeometry() const {
  return PhPrimitiveMesh3d::makeEllipsoidGeometry(
      _size.x() * 0.5f, _size.y() * 0.5f, _size.z() * 0.5f, _segments, _rings);
}

PH_REGISTRATION {
  PhType<PhBoxMesh3dResource>("PhBoxMesh3dResource")
      .module("Phantom.Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .property("size", &PhBoxMesh3dResource::getSize,
                &PhBoxMesh3dResource::setSize)
      .type_meta(PhMeta::MeshPreset, "Box")
      .type_meta(PhMeta::PresetCategory, "Geometry");

  PhType<PhPlaneMesh3dResource>("PhPlaneMesh3dResource")
      .module("Phantom.Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .property("size", &PhPlaneMesh3dResource::getSize,
                &PhPlaneMesh3dResource::setSize)
      .type_meta(PhMeta::MeshPreset, "Plane")
      .type_meta(PhMeta::PresetCategory, "Geometry");

  PhType<PhSphereMesh3dResource>("PhSphereMesh3dResource")
      .module("Phantom.Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .property("radius", &PhSphereMesh3dResource::getRadius,
                &PhSphereMesh3dResource::setRadius)
      .property("segments", &PhSphereMesh3dResource::getSegments,
                &PhSphereMesh3dResource::setSegments)
      .property("rings", &PhSphereMesh3dResource::getRings,
                &PhSphereMesh3dResource::setRings)
      .type_meta(PhMeta::MeshPreset, "Sphere")
      .type_meta(PhMeta::PresetCategory, "Geometry");

  PhType<PhCylinderMesh3dResource>("PhCylinderMesh3dResource")
      .module("Phantom.Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .property("radius", &PhCylinderMesh3dResource::getRadius,
                &PhCylinderMesh3dResource::setRadius)
      .property("height", &PhCylinderMesh3dResource::getHeight,
                &PhCylinderMesh3dResource::setHeight)
      .property("segments", &PhCylinderMesh3dResource::getSegments,
                &PhCylinderMesh3dResource::setSegments)
      .type_meta(PhMeta::MeshPreset, "Cylinder")
      .type_meta(PhMeta::PresetCategory, "Geometry");

  PhType<PhConeMesh3dResource>("PhConeMesh3dResource")
      .module("Phantom.Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .property("radius", &PhConeMesh3dResource::getRadius,
                &PhConeMesh3dResource::setRadius)
      .property("height", &PhConeMesh3dResource::getHeight,
                &PhConeMesh3dResource::setHeight)
      .property("segments", &PhConeMesh3dResource::getSegments,
                &PhConeMesh3dResource::setSegments)
      .type_meta(PhMeta::MeshPreset, "Cone")
      .type_meta(PhMeta::PresetCategory, "Geometry");

  PhType<PhTorusMesh3dResource>("PhTorusMesh3dResource")
      .module("Phantom.Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .property("radius", &PhTorusMesh3dResource::getRadius,
                &PhTorusMesh3dResource::setRadius)
      .property("tubeRadius", &PhTorusMesh3dResource::getTubeRadius,
                &PhTorusMesh3dResource::setTubeRadius)
      .property("segments", &PhTorusMesh3dResource::getSegments,
                &PhTorusMesh3dResource::setSegments)
      .property("rings", &PhTorusMesh3dResource::getRings,
                &PhTorusMesh3dResource::setRings)
      .type_meta(PhMeta::MeshPreset, "Torus")
      .type_meta(PhMeta::PresetCategory, "Geometry");

  PhType<PhCapsuleMesh3dResource>("PhCapsuleMesh3dResource")
      .module("Phantom.Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .property("radius", &PhCapsuleMesh3dResource::getRadius,
                &PhCapsuleMesh3dResource::setRadius)
      .property("height", &PhCapsuleMesh3dResource::getHeight,
                &PhCapsuleMesh3dResource::setHeight)
      .property("segments", &PhCapsuleMesh3dResource::getSegments,
                &PhCapsuleMesh3dResource::setSegments)
      .property("rings", &PhCapsuleMesh3dResource::getRings,
                &PhCapsuleMesh3dResource::setRings)
      .type_meta(PhMeta::MeshPreset, "Capsule")
      .type_meta(PhMeta::PresetCategory, "Geometry");

  PhType<PhEllipsoidMesh3dResource>("PhEllipsoidMesh3dResource")
      .module("Phantom.Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .property("size", &PhEllipsoidMesh3dResource::getSize,
                &PhEllipsoidMesh3dResource::setSize)
      .property("segments", &PhEllipsoidMesh3dResource::getSegments,
                &PhEllipsoidMesh3dResource::setSegments)
      .property("rings", &PhEllipsoidMesh3dResource::getRings,
                &PhEllipsoidMesh3dResource::setRings)
      .type_meta(PhMeta::MeshPreset, "Ellipsoid")
      .type_meta(PhMeta::PresetCategory, "Geometry");
}
