#include "resource/3d/PhPrimitiveMeshResources.hpp"

#include "core/PhMesh3d.hpp"
#include "core/PhPrimitiveMesh3d.hpp"
#include "reflection/PhReflection.hpp"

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

PhVector3f PhBoxMesh3dResource::size() const { return _size; }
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

PhVector2f PhPlaneMesh3dResource::size() const { return _size; }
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

float PhSphereMesh3dResource::radius() const { return _radius; }
void PhSphereMesh3dResource::setRadius(float radius) {
  float v = clampSize(radius);
  if (_radius == v)
    return;
  _radius = v;
  regenerate();
  notifyPropertyChanged("radius");
}
int PhSphereMesh3dResource::segments() const { return _segments; }
void PhSphereMesh3dResource::setSegments(int segments) {
  int v = clampSegments(segments);
  if (_segments == v)
    return;
  _segments = v;
  regenerate();
  notifyPropertyChanged("segments");
}
int PhSphereMesh3dResource::rings() const { return _rings; }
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

float PhCylinderMesh3dResource::radius() const { return _radius; }
void PhCylinderMesh3dResource::setRadius(float radius) {
  float v = clampSize(radius);
  if (_radius == v)
    return;
  _radius = v;
  regenerate();
  notifyPropertyChanged("radius");
}
float PhCylinderMesh3dResource::height() const { return _height; }
void PhCylinderMesh3dResource::setHeight(float height) {
  float v = clampSize(height);
  if (_height == v)
    return;
  _height = v;
  regenerate();
  notifyPropertyChanged("height");
}
int PhCylinderMesh3dResource::segments() const { return _segments; }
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

float PhConeMesh3dResource::radius() const { return _radius; }
void PhConeMesh3dResource::setRadius(float radius) {
  float v = clampSize(radius);
  if (_radius == v)
    return;
  _radius = v;
  regenerate();
  notifyPropertyChanged("radius");
}
float PhConeMesh3dResource::height() const { return _height; }
void PhConeMesh3dResource::setHeight(float height) {
  float v = clampSize(height);
  if (_height == v)
    return;
  _height = v;
  regenerate();
  notifyPropertyChanged("height");
}
int PhConeMesh3dResource::segments() const { return _segments; }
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

float PhTorusMesh3dResource::radius() const { return _radius; }
void PhTorusMesh3dResource::setRadius(float radius) {
  float v = clampSize(radius);
  if (_radius == v)
    return;
  _radius = v;
  regenerate();
  notifyPropertyChanged("radius");
}
float PhTorusMesh3dResource::tubeRadius() const { return _tubeRadius; }
void PhTorusMesh3dResource::setTubeRadius(float tubeRadius) {
  float v = clampSize(tubeRadius);
  if (_tubeRadius == v)
    return;
  _tubeRadius = v;
  regenerate();
  notifyPropertyChanged("tubeRadius");
}
int PhTorusMesh3dResource::segments() const { return _segments; }
void PhTorusMesh3dResource::setSegments(int segments) {
  int v = clampSegments(segments);
  if (_segments == v)
    return;
  _segments = v;
  regenerate();
  notifyPropertyChanged("segments");
}
int PhTorusMesh3dResource::rings() const { return _rings; }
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

float PhCapsuleMesh3dResource::radius() const { return _radius; }
void PhCapsuleMesh3dResource::setRadius(float radius) {
  float v = clampSize(radius);
  if (_radius == v)
    return;
  _radius = v;
  regenerate();
  notifyPropertyChanged("radius");
}
float PhCapsuleMesh3dResource::height() const { return _height; }
void PhCapsuleMesh3dResource::setHeight(float height) {
  float v = clampSize(height);
  if (_height == v)
    return;
  _height = v;
  regenerate();
  notifyPropertyChanged("height");
}
int PhCapsuleMesh3dResource::segments() const { return _segments; }
void PhCapsuleMesh3dResource::setSegments(int segments) {
  int v = clampSegments(segments);
  if (_segments == v)
    return;
  _segments = v;
  regenerate();
  notifyPropertyChanged("segments");
}
int PhCapsuleMesh3dResource::rings() const { return _rings; }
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

PhVector3f PhEllipsoidMesh3dResource::size() const { return _size; }
void PhEllipsoidMesh3dResource::setSize(const PhVector3f &size) {
  PhVector3f v = clampSize(size);
  if (_size == v)
    return;
  _size = v;
  regenerate();
  notifyPropertyChanged("size");
}
int PhEllipsoidMesh3dResource::segments() const { return _segments; }
void PhEllipsoidMesh3dResource::setSegments(int segments) {
  int v = clampSegments(segments);
  if (_segments == v)
    return;
  _segments = v;
  regenerate();
  notifyPropertyChanged("segments");
}
int PhEllipsoidMesh3dResource::rings() const { return _rings; }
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
  PhType<PhBoxMesh3dResource>("BoxMesh3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .property("size", &PhBoxMesh3dResource::size,
                &PhBoxMesh3dResource::setSize)
      .type_meta(PhMeta::MeshPreset, "Box")
      .type_meta(PhMeta::PresetCategory, "Geometry");

  PhType<PhPlaneMesh3dResource>("PlaneMesh3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .property("size", &PhPlaneMesh3dResource::size,
                &PhPlaneMesh3dResource::setSize)
      .type_meta(PhMeta::MeshPreset, "Plane")
      .type_meta(PhMeta::PresetCategory, "Geometry");

  PhType<PhSphereMesh3dResource>("SphereMesh3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .property("radius", &PhSphereMesh3dResource::radius,
                &PhSphereMesh3dResource::setRadius)
      .property("segments", &PhSphereMesh3dResource::segments,
                &PhSphereMesh3dResource::setSegments)
      .property("rings", &PhSphereMesh3dResource::rings,
                &PhSphereMesh3dResource::setRings)
      .type_meta(PhMeta::MeshPreset, "Sphere")
      .type_meta(PhMeta::PresetCategory, "Geometry");

  PhType<PhCylinderMesh3dResource>("CylinderMesh3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .property("radius", &PhCylinderMesh3dResource::radius,
                &PhCylinderMesh3dResource::setRadius)
      .property("height", &PhCylinderMesh3dResource::height,
                &PhCylinderMesh3dResource::setHeight)
      .property("segments", &PhCylinderMesh3dResource::segments,
                &PhCylinderMesh3dResource::setSegments)
      .type_meta(PhMeta::MeshPreset, "Cylinder")
      .type_meta(PhMeta::PresetCategory, "Geometry");

  PhType<PhConeMesh3dResource>("ConeMesh3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .property("radius", &PhConeMesh3dResource::radius,
                &PhConeMesh3dResource::setRadius)
      .property("height", &PhConeMesh3dResource::height,
                &PhConeMesh3dResource::setHeight)
      .property("segments", &PhConeMesh3dResource::segments,
                &PhConeMesh3dResource::setSegments)
      .type_meta(PhMeta::MeshPreset, "Cone")
      .type_meta(PhMeta::PresetCategory, "Geometry");

  PhType<PhTorusMesh3dResource>("TorusMesh3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .property("radius", &PhTorusMesh3dResource::radius,
                &PhTorusMesh3dResource::setRadius)
      .property("tubeRadius", &PhTorusMesh3dResource::tubeRadius,
                &PhTorusMesh3dResource::setTubeRadius)
      .property("segments", &PhTorusMesh3dResource::segments,
                &PhTorusMesh3dResource::setSegments)
      .property("rings", &PhTorusMesh3dResource::rings,
                &PhTorusMesh3dResource::setRings)
      .type_meta(PhMeta::MeshPreset, "Torus")
      .type_meta(PhMeta::PresetCategory, "Geometry");

  PhType<PhCapsuleMesh3dResource>("CapsuleMesh3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .property("radius", &PhCapsuleMesh3dResource::radius,
                &PhCapsuleMesh3dResource::setRadius)
      .property("height", &PhCapsuleMesh3dResource::height,
                &PhCapsuleMesh3dResource::setHeight)
      .property("segments", &PhCapsuleMesh3dResource::segments,
                &PhCapsuleMesh3dResource::setSegments)
      .property("rings", &PhCapsuleMesh3dResource::rings,
                &PhCapsuleMesh3dResource::setRings)
      .type_meta(PhMeta::MeshPreset, "Capsule")
      .type_meta(PhMeta::PresetCategory, "Geometry");

  PhType<PhEllipsoidMesh3dResource>("EllipsoidMesh3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .property("size", &PhEllipsoidMesh3dResource::size,
                &PhEllipsoidMesh3dResource::setSize)
      .property("segments", &PhEllipsoidMesh3dResource::segments,
                &PhEllipsoidMesh3dResource::setSegments)
      .property("rings", &PhEllipsoidMesh3dResource::rings,
                &PhEllipsoidMesh3dResource::setRings)
      .type_meta(PhMeta::MeshPreset, "Ellipsoid")
      .type_meta(PhMeta::PresetCategory, "Geometry");
}
