#include "PhSetPropertyNode.hpp"
#include "PhGraphPort.hpp"
#include "PhObject.hpp"
#include "PhObjectRegistry.hpp"
#include "PhPropertyInfo.hpp"
#include "PhReflection.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

struct PhSetPropertyNode::Impl {
  std::string targetId;
  std::string property;
};

PhSetPropertyNode::PhSetPropertyNode() : _impl(std::make_unique<Impl>()) {
  setName("Set Property");
  addInput("value", "any");
}

PhSetPropertyNode::~PhSetPropertyNode() = default;

const std::string &PhSetPropertyNode::targetId() const {
  return _impl->targetId;
}
void PhSetPropertyNode::setTargetId(const std::string &id) {
  _impl->targetId = id;
  notifyPropertyChanged("targetId");
}
const std::string &PhSetPropertyNode::property() const {
  return _impl->property;
}
void PhSetPropertyNode::setProperty(const std::string &name) {
  _impl->property = name;
  notifyPropertyChanged("property");
}

void PhSetPropertyNode::process() {
  if (_impl->targetId.empty() || _impl->property.empty())
    return;
  auto ins = getInputs();
  if (ins.empty())
    return;
  const PhVariant &value = ins.front()->value();
  if (!value.isValid())
    return;

  PhObject *target = PhObjectRegistry::resolve(_impl->targetId);
  if (!target)
    return;
  auto *type = PhTypeRegistry::getType(&typeid(*target));
  if (!type)
    return;
  if (auto *prop = type->getProperty(_impl->property);
      prop && !prop->isReadOnly())
    prop->setValue(target, value); // direct runtime write
}

PH_REGISTRATION {
  PhType<PhSetPropertyNode>("PhSetPropertyNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .property(
          "targetId", [](const PhSetPropertyNode &n) { return n.targetId(); },
          [](PhSetPropertyNode &n, const std::string &v) { n.setTargetId(v); })
      .property_meta("ref", "object")
      .property(
          "property", [](const PhSetPropertyNode &n) { return n.property(); },
          [](PhSetPropertyNode &n, const std::string &v) { n.setProperty(v); })
      .property_meta("ref", "property");
}
