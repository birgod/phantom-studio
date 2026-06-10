#include "PhGraphPort.hpp"
#include "PhReflection.hpp"

struct PhGraphPort::Impl {
  PhGraphNode *node = nullptr;
  PhGraphPortDirection direction = PhGraphPortDirection::Input;
  std::string dataType = "any";
  bool allowsMultiple = false;
  PhVariant value;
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
void PhGraphPort::setNode(PhGraphNode *node) { _impl->node = node; }

const PhVariant &PhGraphPort::value() const { return _impl->value; }
void PhGraphPort::setValue(PhVariant value) { _impl->value = std::move(value); }

PH_REGISTRATION {
  PhType<PhGraphPort>("PhGraphPort")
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
          "allowsMultiple",
          [](const PhGraphPort &p) { return p.allowsMultipleConnections(); },
          [](PhGraphPort &p, bool v) { p.setAllowsMultipleConnections(v); });
}
