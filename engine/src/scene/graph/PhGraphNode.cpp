#include "PhGraphNode.hpp"
#include "PhMath.hpp"
#include "PhReflection.hpp"
#include "PhScriptHook.hpp"
#include <algorithm>

struct PhGraphNode::Impl {
  PhGraphScene *graph = nullptr;
  PhGroupNode *parent = nullptr;
  PhVector2f position{0.0f, 0.0f};
  float width = 0.0f;
  PhGraphExecutionPolicy executionPolicy = PhGraphExecutionPolicy::EveryFrame;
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

PhGraphExecutionPolicy PhGraphNode::executionPolicy() const {
  return _impl->executionPolicy;
}
void PhGraphNode::setExecutionPolicy(PhGraphExecutionPolicy policy) {
  if (_impl->executionPolicy == policy)
    return;
  _impl->executionPolicy = policy;
  notifyPropertyChanged("executionPolicy");
}

PhGraphPort *PhGraphNode::addInput(const std::string &name,
                                   std::string dataType, PhGraphPortKind kind) {
  auto port = std::make_shared<PhGraphPort>(name, PhGraphPortDirection::Input,
                                            std::move(dataType));
  port->setKind(kind);
  auto *raw = port.get();
  addPort(std::move(port));
  return raw;
}

PhGraphPort *PhGraphNode::addOutput(const std::string &name,
                                    std::string dataType,
                                    PhGraphPortKind kind) {
  auto port = std::make_shared<PhGraphPort>(name, PhGraphPortDirection::Output,
                                            std::move(dataType));
  port->setKind(kind);
  auto *raw = port.get();
  addPort(std::move(port));
  return raw;
}

PhGraphPort *PhGraphNode::addDataInput(const std::string &name,
                                       const std::string &dataType) {
  return addInput(name, dataType, PhGraphPortKind::Data);
}

PhGraphPort *PhGraphNode::addDataOutput(const std::string &name,
                                        const std::string &dataType) {
  return addOutput(name, dataType, PhGraphPortKind::Data);
}

PhGraphPort *PhGraphNode::addExecInput(const std::string &name) {
  return addInput(name, "exec", PhGraphPortKind::Exec);
}

PhGraphPort *PhGraphNode::addExecOutput(const std::string &name) {
  return addOutput(name, "exec", PhGraphPortKind::Exec);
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

bool PhGraphNode::removePortByName(const std::string &name) {
  if (auto *port = findPortByName(name)) {
    removePort(port);
    return true;
  }
  return false;
}

std::shared_ptr<PhGraphPort> PhGraphNode::detachPort(PhGraphPort *port) {
  for (auto it = _impl->ports.begin(); it != _impl->ports.end(); ++it)
    if (it->get() == port) {
      auto owned = std::move(*it);
      _impl->ports.erase(it);
      owned->setNode(nullptr);
      return owned;
    }
  return nullptr;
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

size_t PhGraphNode::getInputCount() const { return getInputs().size(); }

size_t PhGraphNode::getOutputCount() const { return getOutputs().size(); }

size_t PhGraphNode::getPortCount() const { return _impl->ports.size(); }

PhGraphPort *PhGraphNode::findPort(const std::string &id) const {
  for (const auto &p : _impl->ports)
    if (p->getId() == id)
      return p.get();
  return nullptr;
}

PhGraphPort *PhGraphNode::findPortByName(const std::string &name) const {
  for (const auto &p : _impl->ports)
    if (p->getName() == name)
      return p.get();
  return nullptr;
}

PhGraphPort *PhGraphNode::findInput(const std::string &name) const {
  for (const auto &p : _impl->ports)
    if (p->isInput() && p->getName() == name)
      return p.get();
  return nullptr;
}

PhGraphPort *PhGraphNode::findOutput(const std::string &name) const {
  for (const auto &p : _impl->ports)
    if (p->isOutput() && p->getName() == name)
      return p.get();
  return nullptr;
}

PhGraphScene *PhGraphNode::getGraph() const { return _impl->graph; }
void PhGraphNode::setGraph(PhGraphScene *graph) { _impl->graph = graph; }

PhGroupNode *PhGraphNode::getParent() const { return _impl->parent; }
void PhGraphNode::setParent(PhGroupNode *parent) { _impl->parent = parent; }

// The node's evaluation. Nothing by itself -- a node kind does the work, and a
// script may do it instead of writing a C++ node at all.
void PhGraphNode::process() { phCallScriptHook(this, "process"); }

bool PhGraphNode::needsGraphTick() const { return false; }

PH_REGISTRATION {
  PhType<PhGraphNode>("GraphNode")
      .module("SceneGraph")
      .constructor<>()
      .constructor<const std::string &>()
      .script_host_for("GraphNode")
      .base_class<PhSceneObject>()
      // A script may evaluate the node instead of a C++ kind doing it.
      .virtual_method("process", &PhGraphNode::process)
      .property(
          "position", [](const PhGraphNode &n) { return n.position(); },
          [](PhGraphNode &n, const PhVector2f &v) { n.setPosition(v); })
      .property(
          "width", [](const PhGraphNode &n) { return n.width(); },
          [](PhGraphNode &n, float v) { n.setWidth(v); })
      .property(
          "executionPolicy",
          [](const PhGraphNode &n) {
            return static_cast<int>(n.executionPolicy());
          },
          [](PhGraphNode &n, int v) {
            n.setExecutionPolicy(static_cast<PhGraphExecutionPolicy>(v));
          })
      .readonly_property("inputs", &PhGraphNode::getInputs)
      .readonly_property("inputCount",
                         [](const PhGraphNode &n) {
                           return static_cast<int64_t>(n.getInputCount());
                         })
      .readonly_property("outputs", &PhGraphNode::getOutputs)
      .readonly_property("outputCount",
                         [](const PhGraphNode &n) {
                           return static_cast<int64_t>(n.getOutputCount());
                         })
      .readonly_property("ports", &PhGraphNode::getAllPorts)
      .readonly_property("portCount",
                         [](const PhGraphNode &n) {
                           return static_cast<int64_t>(n.getPortCount());
                         })
      .method("addDataInput", &PhGraphNode::addDataInput)
      .params({"name", "dataType"})
      .defaults({"any"})
      .method("addDataOutput", &PhGraphNode::addDataOutput)
      .params({"name", "dataType"})
      .defaults({"any"})
      .method("addExecInput", &PhGraphNode::addExecInput)
      .params({"name"})
      .method("addExecOutput", &PhGraphNode::addExecOutput)
      .params({"name"})
      .method("removePort", &PhGraphNode::removePort)
      .params({"port"})
      .method("removePortByName", &PhGraphNode::removePortByName)
      .params({"name"})
      .method("getInputs", &PhGraphNode::getInputs)
      .method("getOutputs", &PhGraphNode::getOutputs)
      .method("getAllPorts", &PhGraphNode::getAllPorts)
      .method("findPort", &PhGraphNode::findPort)
      .method("findPortByName", &PhGraphNode::findPortByName)
      .method("findInput", &PhGraphNode::findInput)
      .method("findOutput", &PhGraphNode::findOutput);
}
