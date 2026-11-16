#include "scene/graph/PhGraphConnection.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhGraphConnection::Impl {
  PhRef<PhGraphPort> from;
  PhRef<PhGraphPort> to;
  // Endpoint ids kept independently so they survive a port being unresolved
  // (e.g. loaded before the owning node) or destroyed.
  std::string fromId;
  std::string toId;
};

PhGraphConnection::PhGraphConnection() : _impl(std::make_unique<Impl>()) {
  setName("Connection");
}

PhGraphConnection::PhGraphConnection(PhGraphPort *from, PhGraphPort *to)
    : PhGraphConnection() {
  setFromPort(from);
  setToPort(to);
}

PhGraphConnection::~PhGraphConnection() = default;

PhGraphPort *PhGraphConnection::fromPort() const { return _impl->from.get(); }
PhGraphPort *PhGraphConnection::toPort() const { return _impl->to.get(); }

void PhGraphConnection::setFromPort(PhGraphPort *port) {
  _impl->from = port;
  _impl->fromId = port ? port->getId() : std::string{};
}
void PhGraphConnection::setToPort(PhGraphPort *port) {
  _impl->to = port;
  _impl->toId = port ? port->getId() : std::string{};
}

std::string PhGraphConnection::fromPortId() const {
  if (auto *p = _impl->from.get())
    return p->getId();
  return _impl->fromId;
}
std::string PhGraphConnection::toPortId() const {
  if (auto *p = _impl->to.get())
    return p->getId();
  return _impl->toId;
}
void PhGraphConnection::setFromPortId(const std::string &id) {
  _impl->fromId = id;
  _impl->from.reset();
}
void PhGraphConnection::setToPortId(const std::string &id) {
  _impl->toId = id;
  _impl->to.reset();
}

bool PhGraphConnection::isValid() const {
  return _impl->from.isValid() && _impl->to.isValid();
}

PH_REGISTRATION {
  PhType<PhGraphConnection>("GraphConnection")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhObject>()
      .property(
          "fromPortId",
          [](const PhGraphConnection &c) { return c.fromPortId(); },
          [](PhGraphConnection &c, const std::string &v) {
            c.setFromPortId(v);
          })
      .property(
          "toPortId", [](const PhGraphConnection &c) { return c.toPortId(); },
          [](PhGraphConnection &c, const std::string &v) { c.setToPortId(v); })
      .readonly_property("fromPort", &PhGraphConnection::fromPort)
      .readonly_property("toPort", &PhGraphConnection::toPort)
      .readonly_property("valid", &PhGraphConnection::isValid);
}
