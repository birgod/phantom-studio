#include "graph/PhGraphConnection.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

struct PhGraphConnection::Impl {
  PhRef<PhGraphPort> from;
  PhRef<PhGraphPort> to;
  // Endpoint ids kept independently so they survive a port being unresolved
  // (e.g. loaded before the owning node) or destroyed.
  std::string fromId;
  std::string toId;
  std::vector<PhVector2f> points;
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
  _impl->fromId = port ? port->id() : std::string{};
}
void PhGraphConnection::setToPort(PhGraphPort *port) {
  _impl->to = port;
  _impl->toId = port ? port->id() : std::string{};
}

std::string PhGraphConnection::fromPortId() const {
  if (auto *p = _impl->from.get())
    return p->id();
  return _impl->fromId;
}
std::string PhGraphConnection::toPortId() const {
  if (auto *p = _impl->to.get())
    return p->id();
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

const std::vector<PhVector2f> &PhGraphConnection::points() const {
  return _impl->points;
}
void PhGraphConnection::setPoints(const std::vector<PhVector2f> &points) {
  _impl->points = points;
  notifyPropertyChanged("points");
}

bool PhGraphConnection::isValid() const {
  return _impl->from.isValid() && _impl->to.isValid();
}

PH_REGISTRATION {
  PhType<PhGraphConnection>("GraphConnection")
      .module("Graph")
      .constructor<>()
      .base<PhObject>()
      .property("fromPortId", &PhGraphConnection::fromPortId,
                &PhGraphConnection::setFromPortId)
      .property("toPortId", &PhGraphConnection::toPortId,
                &PhGraphConnection::setToPortId)
      .property("points", &PhGraphConnection::points,
                &PhGraphConnection::setPoints)
      .meta(PhMeta::Description, "Where the wire goes on its way")
      .meta(PhMeta::OmitWhen, "empty")
      .readOnlyProperty("fromPort", &PhGraphConnection::fromPort)
      .readOnlyProperty("toPort", &PhGraphConnection::toPort)
      .readOnlyProperty("valid", &PhGraphConnection::isValid);
}
