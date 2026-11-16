#include "scene/3d/components/physics/PhTactileSensorComponent3d.hpp"

#include "reflection/PhReflection.hpp"

struct PhTactileSensorComponent3d::Impl {
  std::vector<PhVector3f> positions;
  std::vector<PhVector3f> normals;
  std::vector<PhVector3f> tangent1;
  std::vector<PhVector3f> tangent2;
  std::vector<uint32_t> triangles;
  std::vector<float> values;
};

PhTactileSensorComponent3d::PhTactileSensorComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhTactileSensorComponent3d::~PhTactileSensorComponent3d() = default;

const std::vector<PhVector3f> &
PhTactileSensorComponent3d::getTaxelPositions() const {
  return _impl->positions;
}

void PhTactileSensorComponent3d::setTaxelPositions(
    std::vector<PhVector3f> positions) {
  _impl->positions = std::move(positions);
  _impl->values.assign(3 * _impl->positions.size(), 0.0f);
  notifyPropertyChanged("taxelPositions");
  notifyPropertyChanged("values");
}

const std::vector<PhVector3f> &
PhTactileSensorComponent3d::getTaxelNormals() const {
  return _impl->normals;
}

void PhTactileSensorComponent3d::setTaxelNormals(
    std::vector<PhVector3f> normals) {
  _impl->normals = std::move(normals);
  notifyPropertyChanged("taxelNormals");
}

const std::vector<PhVector3f> &
PhTactileSensorComponent3d::getTaxelTangent1() const {
  return _impl->tangent1;
}

void PhTactileSensorComponent3d::setTaxelTangent1(
    std::vector<PhVector3f> tangent) {
  _impl->tangent1 = std::move(tangent);
  notifyPropertyChanged("taxelTangent1");
}

const std::vector<PhVector3f> &
PhTactileSensorComponent3d::getTaxelTangent2() const {
  return _impl->tangent2;
}

void PhTactileSensorComponent3d::setTaxelTangent2(
    std::vector<PhVector3f> tangent) {
  _impl->tangent2 = std::move(tangent);
  notifyPropertyChanged("taxelTangent2");
}

const std::vector<uint32_t> &PhTactileSensorComponent3d::getTriangles() const {
  return _impl->triangles;
}

void PhTactileSensorComponent3d::setTriangles(std::vector<uint32_t> triangles) {
  _impl->triangles = std::move(triangles);
  notifyPropertyChanged("triangles");
}

const std::vector<float> &PhTactileSensorComponent3d::getValues() const {
  return _impl->values;
}

void PhTactileSensorComponent3d::applyValues(std::vector<float> values) {
  if (values.size() != 3 * _impl->positions.size())
    values.resize(3 * _impl->positions.size(), 0.0f);
  _impl->values = std::move(values);
  notifyPropertyChanged("values");
}

PH_REGISTRATION {
  PhType<PhTactileSensorComponent3d>("TactileSensorComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Tactile Sensor")
      .type_meta(PhMeta::PresetCategory, "Physics")
      .type_meta(PhMeta::RequiresFeature, "TactileSensors")
      .property("taxelPositions",
                &PhTactileSensorComponent3d::getTaxelPositions,
                &PhTactileSensorComponent3d::setTaxelPositions)
      .property("taxelNormals", &PhTactileSensorComponent3d::getTaxelNormals,
                &PhTactileSensorComponent3d::setTaxelNormals)
      .property("taxelTangent1", &PhTactileSensorComponent3d::getTaxelTangent1,
                &PhTactileSensorComponent3d::setTaxelTangent1)
      .property("taxelTangent2", &PhTactileSensorComponent3d::getTaxelTangent2,
                &PhTactileSensorComponent3d::setTaxelTangent2)
      .property("triangles", &PhTactileSensorComponent3d::getTriangles,
                &PhTactileSensorComponent3d::setTriangles)
      .readonly_property("values", &PhTactileSensorComponent3d::getValues)
      .meta(PhMeta::Transient, true);
}
