#include "PhGetPropertyNode.hpp"
#include "PhGraphPort.hpp"
#include "PhObject.hpp"
#include "PhObjectRegistry.hpp"
#include "PhPropertyInfo.hpp"
#include "PhReflection.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

struct PhGetPropertyNode::Impl {
  std::string targetId;
  std::string property;
};

PhGetPropertyNode::PhGetPropertyNode() : _impl(std::make_unique<Impl>()) {
  setName("Get Property");
  addOutput("value", "any");
}

PhGetPropertyNode::~PhGetPropertyNode() = default;

const std::string &PhGetPropertyNode::targetId() const {
  return _impl->targetId;
}
void PhGetPropertyNode::setTargetId(const std::string &id) {
  _impl->targetId = id;
  notifyPropertyChanged("targetId");
}
const std::string &PhGetPropertyNode::property() const {
  return _impl->property;
}
void PhGetPropertyNode::setProperty(const std::string &name) {
  _impl->property = name;
  notifyPropertyChanged("property");
}

void PhGetPropertyNode::process() {
  auto outs = getOutputs();
  if (outs.empty() || _impl->targetId.empty() || _impl->property.empty())
    return;
  PhObject *target = PhObjectRegistry::resolve(_impl->targetId);
  if (!target)
    return;
  auto *type = PhTypeRegistry::getType(&typeid(*target));
  if (!type)
    return;
  if (auto *prop = type->getProperty(_impl->property))
    outs.front()->setValue(prop->getValue(target));
}

PH_REGISTRATION {
  PhType<PhGetPropertyNode>("PhGetPropertyNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .property(
          "targetId", [](const PhGetPropertyNode &n) { return n.targetId(); },
          [](PhGetPropertyNode &n, const std::string &v) { n.setTargetId(v); })
      .property_meta("ref", "object")
      .property(
          "property", [](const PhGetPropertyNode &n) { return n.property(); },
          [](PhGetPropertyNode &n, const std::string &v) { n.setProperty(v); })
      .property_meta("ref", "property");
}
