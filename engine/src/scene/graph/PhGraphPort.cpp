#include "scene/graph/PhGraphPort.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphScene.hpp"

namespace {
bool samePortValue(const PhVariant &a, const PhVariant &b) {
  if (a.getValueType() != b.getValueType()) {
    if (a.isNumeric() && b.isNumeric())
      return a.toReal() == b.toReal();
    return false;
  }
  if (!a.isValid() || a.isNull())
    return true;
  if (a.isBool())
    return a.toBool() == b.toBool();
  if (a.isNumeric())
    return a.toReal() == b.toReal();
  if (a.isString())
    return a.toString() == b.toString();
  if (a.isObjectRef())
    return a.getObjectRef() == b.getObjectRef();
  if (a.isRawRef())
    return a.getRawPtr() == b.getRawPtr();
  return false;
}
} // namespace

struct PhGraphPort::Impl {
  PhGraphNode *node = nullptr;
  PhGraphPortDirection direction = PhGraphPortDirection::Input;
  PhGraphPortKind kind = PhGraphPortKind::Data;
  std::string dataType = "any";
  bool allowsMultiple = false;
  std::string drivesProperty;
  PhVariant value;
  uint64_t revision = 0;
  uint64_t pulses = 0;
};

PhGraphPort::PhGraphPort() : _impl(std::make_unique<Impl>()) {
  setName("Port");
}

PhGraphPort::PhGraphPort(const std::string &name,
                         PhGraphPortDirection direction, std::string dataType)
    : _impl(std::make_unique<Impl>()) {
  setName(name);
  _impl->direction = direction;
  _impl->dataType = std::move(dataType);
}

PhGraphPort::~PhGraphPort() = default;

PhGraphPortDirection PhGraphPort::direction() const { return _impl->direction; }
void PhGraphPort::setDirection(PhGraphPortDirection direction) {
  if (_impl->direction == direction)
    return;
  _impl->direction = direction;
  notifyPropertyChanged("direction");
}
bool PhGraphPort::isInput() const {
  return _impl->direction == PhGraphPortDirection::Input;
}
bool PhGraphPort::isOutput() const {
  return _impl->direction == PhGraphPortDirection::Output;
}

const std::string &PhGraphPort::dataType() const { return _impl->dataType; }
void PhGraphPort::setDataType(const std::string &dataType) {
  if (_impl->dataType == dataType)
    return;
  _impl->dataType = dataType;
  notifyPropertyChanged("dataType");
}

PhGraphPortKind PhGraphPort::kind() const { return _impl->kind; }
void PhGraphPort::setKind(PhGraphPortKind kind) {
  if (_impl->kind == kind)
    return;
  _impl->kind = kind;
  notifyPropertyChanged("kind");
}
bool PhGraphPort::isData() const {
  return _impl->kind == PhGraphPortKind::Data;
}
bool PhGraphPort::isExec() const {
  return _impl->kind == PhGraphPortKind::Exec;
}

bool PhGraphPort::allowsMultipleConnections() const {
  return _impl->allowsMultiple;
}
void PhGraphPort::setAllowsMultipleConnections(bool allows) {
  if (_impl->allowsMultiple == allows)
    return;
  _impl->allowsMultiple = allows;
  notifyPropertyChanged("allowsMultiple");
}

PhGraphNode *PhGraphPort::getNode() const { return _impl->node; }
void PhGraphPort::setNode(PhGraphNode *node) {
  _impl->node = node;
  if (const PhScene *scene = node ? node->getGraph() : nullptr)
    setAffinity(scene);
}

const PhVariant &PhGraphPort::value() const { return _impl->value; }
void PhGraphPort::setValue(PhVariant value) {
  if (samePortValue(_impl->value, value))
    return;
  _impl->value = std::move(value);
  ++_impl->revision;
}
void PhGraphPort::receivePulse() {
  _impl->value = PhVariant(++_impl->pulses);
  ++_impl->revision;
}
void PhGraphPort::forgetPulses() { _impl->value = PhVariant(); }
uint64_t PhGraphPort::revision() const { return _impl->revision; }

const std::string &PhGraphPort::drivesProperty() const {
  return _impl->drivesProperty;
}
void PhGraphPort::setDrivesProperty(const std::string &property) {
  _impl->drivesProperty = property;
}

PH_REGISTRATION {
  PhType<PhGraphPort>("GraphPort")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhObject>()
      .property(
          "direction",
          [](const PhGraphPort &p) { return static_cast<int>(p.direction()); },
          [](PhGraphPort &p, int v) {
            p.setDirection(static_cast<PhGraphPortDirection>(v));
          })
      .property(
          "dataType", [](const PhGraphPort &p) { return p.dataType(); },
          [](PhGraphPort &p, const std::string &v) { p.setDataType(v); })
      .property(
          "kind",
          [](const PhGraphPort &p) { return static_cast<int>(p.kind()); },
          [](PhGraphPort &p, int v) {
            p.setKind(static_cast<PhGraphPortKind>(v));
          })
      .property(
          "allowsMultiple",
          [](const PhGraphPort &p) { return p.allowsMultipleConnections(); },
          [](PhGraphPort &p, bool v) { p.setAllowsMultipleConnections(v); })
      .property(
          "drivesProperty",
          [](const PhGraphPort &p) { return p.drivesProperty(); },
          [](PhGraphPort &p, const std::string &v) { p.setDrivesProperty(v); })
      .readonly_property("node", &PhGraphPort::getNode)
      .property("value", &PhGraphPort::value, &PhGraphPort::setValue)
      .readonly_property("revision",
                         [](const PhGraphPort &p) {
                           return static_cast<int64_t>(p.revision());
                         })
      .method("isInput", &PhGraphPort::isInput)
      .method("isOutput", &PhGraphPort::isOutput)
      .method("isData", &PhGraphPort::isData)
      .method("isExec", &PhGraphPort::isExec);
}

PH_REGISTRATION {
  // Ports are described to remote callers (SceneServer.getObjectDirectory), so
  // their direction and kind need names rather than raw integers.
  PhEnum<PhGraphPortDirection>("GraphPortDirection")
      .module("SceneGraph")
      .value("Input", PhGraphPortDirection::Input)
      .value("Output", PhGraphPortDirection::Output);

  PhEnum<PhGraphPortKind>("GraphPortKind")
      .module("SceneGraph")
      .value("Data", PhGraphPortKind::Data)
      .value("Exec", PhGraphPortKind::Exec);
}
