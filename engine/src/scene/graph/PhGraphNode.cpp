#include "PhGraphNode.hpp"
#include "PhMath.hpp"
#include "PhReflection.hpp"
#include <algorithm>

struct PhGraphNode::Impl {
  PhGraphScene *graph = nullptr;
  PhVector2f position{0.0f, 0.0f};
  float width = 0.0f;
  std::vector<std::shared_ptr<PhGraphPort>> ports;
};

PhGraphNode::PhGraphNode() : PhGraphNode("Node") {}

PhGraphNode::PhGraphNode(const std::string &name)
    : _impl(std::make_unique<Impl>()) {
  setName(name);
}

PhGraphNode::~PhGraphNode() {
  for (auto &p : _impl->ports)
    if (p)
      p->setNode(nullptr);
  _impl->ports.clear();
}

const PhVector2f &PhGraphNode::position() const { return _impl->position; }
void PhGraphNode::setPosition(const PhVector2f &position) {
  if (fuzzyEqual(_impl->position.x(), position.x()) &&
      fuzzyEqual(_impl->position.y(), position.y()))
    return;
  _impl->position = position;
  notifyPropertyChanged("position");
}

float PhGraphNode::width() const { return _impl->width; }
void PhGraphNode::setWidth(float width) {
  if (fuzzyEqual(_impl->width, width))
    return;
  _impl->width = width;
  notifyPropertyChanged("width");
}

PhGraphPort *PhGraphNode::addInput(const std::string &name,
                                   std::string dataType) {
  auto port = std::make_shared<PhGraphPort>(
      name, PhGraphPortDirection::Input, std::move(dataType));
  auto *raw = port.get();
  addPort(std::move(port));
  return raw;
}

PhGraphPort *PhGraphNode::addOutput(const std::string &name,
                                    std::string dataType) {
  auto port = std::make_shared<PhGraphPort>(
      name, PhGraphPortDirection::Output, std::move(dataType));
  auto *raw = port.get();
  addPort(std::move(port));
  return raw;
}

void PhGraphNode::addPort(std::shared_ptr<PhGraphPort> port) {
  if (!port)
    return;
  port->setNode(this);
  _impl->ports.push_back(std::move(port));
}

void PhGraphNode::removePort(PhGraphPort *port) {
  _impl->ports.erase(
      std::remove_if(_impl->ports.begin(), _impl->ports.end(),
                     [port](const auto &p) { return p.get() == port; }),
      _impl->ports.end());
}

std::shared_ptr<PhGraphPort> PhGraphNode::getPortShared(size_t index) const {
  if (index >= _impl->ports.size())
    return nullptr;
  return _impl->ports[index];
}

std::vector<PhGraphPort *> PhGraphNode::getInputs() const {
  std::vector<PhGraphPort *> result;
  for (const auto &p : _impl->ports)
    if (p->isInput())
      result.push_back(p.get());
  return result;
}

std::vector<PhGraphPort *> PhGraphNode::getOutputs() const {
  std::vector<PhGraphPort *> result;
  for (const auto &p : _impl->ports)
    if (p->isOutput())
      result.push_back(p.get());
  return result;
}

std::vector<PhGraphPort *> PhGraphNode::getAllPorts() const {
  std::vector<PhGraphPort *> result;
  result.reserve(_impl->ports.size());
  for (const auto &p : _impl->ports)
    result.push_back(p.get());
  return result;
}

PhGraphPort *PhGraphNode::findPort(const std::string &id) const {
  for (const auto &p : _impl->ports)
    if (p->getId() == id)
      return p.get();
  return nullptr;
}

PhGraphScene *PhGraphNode::getGraph() const { return _impl->graph; }
void PhGraphNode::setGraph(PhGraphScene *graph) { _impl->graph = graph; }

void PhGraphNode::process() {}

PH_REGISTRATION {
  PhType<PhGraphNode>("PhGraphNode")
      .constructor<>()
      .constructor<const std::string &>()
      .base_class<PhSceneObject>()
      .property(
          "position", [](const PhGraphNode &n) { return n.position(); },
          [](PhGraphNode &n, const PhVector2f &v) { n.setPosition(v); })
      .property(
          "width", [](const PhGraphNode &n) { return n.width(); },
          [](PhGraphNode &n, float v) { n.setWidth(v); });
}
