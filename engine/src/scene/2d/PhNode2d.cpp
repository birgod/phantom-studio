#include "scene/2d/PhNode2d.hpp"

#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/2d/PhComponent2d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <Eigen/Geometry>

struct PhNode2d::Impl {
  PhVector2f position{0.0f, 0.0f};
  float rotation = 0.0f; // degrees
  PhVector2f scale{1.0f, 1.0f};
};

PhNode2d::PhNode2d() : PhNode2d("Node") {}

PhNode2d::PhNode2d(const std::string &name) : _impl(std::make_unique<Impl>()) {
  setName(name);
}

PhNode2d::~PhNode2d() = default;

bool PhNode2d::acceptsComponent(const PhComponent &component) const {
  return dynamic_cast<const PhComponent2d *>(&component) != nullptr;
}

std::unique_ptr<PhSceneNode> PhNode2d::makeNode(const std::string &name) const {
  return std::make_unique<PhNode2d>(name);
}

bool PhNode2d::acceptsChild(const PhSceneNode &child) const {
  return dynamic_cast<const PhNode2d *>(&child) != nullptr;
}

std::shared_ptr<PhComponent>
PhNode2d::makeComponent(const std::string &typeName) const {
  auto made = phMakeNodeComponent(typeName);
  return made && acceptsComponent(*made) ? made : nullptr;
}

const PhVector2f &PhNode2d::position() const { return _impl->position; }

void PhNode2d::setPosition(const PhVector2f &position) {
  if (fuzzyEqual(_impl->position.x(), position.x()) &&
      fuzzyEqual(_impl->position.y(), position.y()))
    return;
  _impl->position = position;
  notifyPropertyChanged("position");
}

float PhNode2d::rotation() const { return _impl->rotation; }

void PhNode2d::setRotation(float degrees) {
  if (fuzzyEqual(_impl->rotation, degrees))
    return;
  _impl->rotation = degrees;
  notifyPropertyChanged("rotation");
}

const PhVector2f &PhNode2d::scale() const { return _impl->scale; }

void PhNode2d::setScale(const PhVector2f &scale) {
  if (fuzzyEqual(_impl->scale.x(), scale.x()) &&
      fuzzyEqual(_impl->scale.y(), scale.y()))
    return;
  _impl->scale = scale;
  notifyPropertyChanged("scale");
}

PhMatrix4f PhNode2d::localMatrix() const {
  if (_impl->rotation == 0.0f) {
    PhMatrix4f upright = PhMatrix4f::Identity();
    upright(0, 0) = _impl->scale.x();
    upright(1, 1) = _impl->scale.y();
    upright(0, 3) = _impl->position.x();
    upright(1, 3) = _impl->position.y();
    return upright;
  }
  const Eigen::Affine3f local =
      Eigen::Translation3f(_impl->position.x(), _impl->position.y(), 0.0f) *
      Eigen::AngleAxisf(deg2rad(_impl->rotation), Eigen::Vector3f::UnitZ()) *
      Eigen::Scaling(_impl->scale.x(), _impl->scale.y(), 1.0f);
  return PhMatrix4f(local.matrix());
}

PhMatrix4f PhNode2d::worldMatrix() const {
  if (auto *outer = parent())
    return outer->worldMatrix() * localMatrix();
  return localMatrix();
}

PhVector2f PhNode2d::worldPosition() const {
  const PhMatrix4f world = worldMatrix();
  return {world(0, 3), world(1, 3)};
}

PhVector2f PhNode2d::worldToLocal(const PhVector2f &world) const {
  const PhMatrix4f inverse = worldMatrix().inverse();
  return {inverse(0, 0) * world.x() + inverse(0, 1) * world.y() + inverse(0, 3),
          inverse(1, 0) * world.x() + inverse(1, 1) * world.y() +
              inverse(1, 3)};
}

PhNode2d *PhNode2d::createChild(const std::string &name) {
  return addChild(std::make_unique<PhNode2d>(name));
}

bool PhNode2d::isTransformProperty(std::string_view name) {
  // "position.x" is the position.
  name = name.substr(0, name.find('.'));
  return name == "position" || name == "rotation" || name == "scale";
}

PH_REGISTRATION {
  PhType<PhNode2d>("Node2d")
      .module("Scene2d")
      .constructor<>()
      .constructor<const std::string &>()
      .base<PhSceneNode>()
      .scriptable()
      .typeMeta(PhMeta::ComponentBase, "Component2d")
      .typeMeta(PhMeta::TransformProperties, "position rotation scale")
      .property("position", &PhNode2d::position, &PhNode2d::setPosition)
      .property("rotation", &PhNode2d::rotation, &PhNode2d::setRotation)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Decimals, 2)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description, "Degrees, counter-clockwise")
      .property("scale", &PhNode2d::scale, &PhNode2d::setScale)
      .readOnlyProperty("parent", &PhNode2d::parent)
      .readOnlyProperty("children", &PhNode2d::children)
      .readOnlyProperty("components", &PhNode2d::allComponents<>)
      .method("createChild", &PhNode2d::createChild)
      .params({"name"})
      .defaults({"Node"})
      .method("getChild", &PhNode2d::getChild)
      .params({"index"})
      .method("findChild", &PhNode2d::findChild)
      .params({"name", "recursive"})
      .defaults({false})
      .method("findByPath", &PhNode2d::findByPath)
      .params({"path"})
      .meta(PhMeta::ReadOnly)
      .method("getComponentShared", &PhNode2d::getComponentShared<>)
      .params({"index"})
      .method("createComponent", &PhNode2d::createComponent<>)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component2d")
      .method("createComponentWithProperties",
              &PhNode2d::createComponentWithProperties<>)
      .params({"typeName", "properties"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component2d")
      .method("findComponent", &PhNode2d::findComponent<>)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component2d")
      .method("findComponents", &PhNode2d::findComponents<>)
      .params({"typeName"})
      .method("findComponentInChildren", &PhNode2d::findComponentInChildren<>)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component2d")
      .method("findComponentInParent", &PhNode2d::findComponentInParent<>)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component2d")
      .method("allComponents", &PhNode2d::allComponents<>)
      .method("worldPosition", &PhNode2d::worldPosition)
      .meta(PhMeta::ReadOnly);
}
