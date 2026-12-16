#include "scene/graph/PhGraphNode.hpp"

#include "PhEngine.hpp"
#include "command/property/PhPropertyEditSession.hpp"
#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeChain.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphContainer.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGraphTaskNode.hpp"
#include "scene/graph/PhGraphValue.hpp"
#include "scene/graph/PhGroupNode.hpp"
#include "scene/graph/run/PhGraphRunServer.hpp"
#include "scripting/PhScriptClass.hpp"
#include "scripting/PhScriptHook.hpp"
#include "scripting/PhScriptHost.hpp"
#include "scripting/PhScriptInstance.hpp"
#include "scripting/PhScriptType.hpp"

#include <algorithm>
#include <map>

namespace {

// A declared type as the graph names it. The vocabulary is the graph's own
// ("number" covers every width of number, and a connection is allowed when the
// words match), so it is spelled here rather than in each language backend --
// which knows the declared type and nothing about pins.
//
// Anything unlisted is "any", which connects to everything: an annotation the
// graph has no word for should not stop a wire from being drawn.
std::string portDataTypeOf(const PhTypeInfo *type) {
  if (!type)
    return "any";
  // Integers by the names reflection gives them (PhTypeTraits::integerName).
  static const std::map<std::string, std::string> words = {
      {"bool", "bool"},          {"char", "string"},
      {"signed char", "number"}, {"unsigned char", "number"},
      {"short", "number"},       {"unsigned short", "number"},
      {"int", "number"},         {"unsigned int", "number"},
      {"long", "number"},        {"unsigned long", "number"},
      {"float", "number"},       {"double", "number"},
      {"std::string", "string"}, {"string", "string"},
      {"Vector2f", "vec2"},      {"Vector3f", "vec3"},
      {"Image", "image"},        {"Tensor", "tensor"},
      {"list", "json"},          {"dict", "json"},
  };
  const std::string &name = type->getName();
  if (const auto it = words.find(name); it != words.end())
    return it->second;
  // std::string is registered under its demangled spelling, which is neither
  // "string" nor stable enough to list.
  return name.find("basic_string") == std::string::npos ? "any" : "string";
}

const PhScriptClass *scriptClassOf(const PhObject &object) {
  return PhScriptType::classOf(object.getTypeInfo());
}

} // namespace

struct PhGraphNode::Impl {
  PhGraphScene *graph = nullptr;
  PhGroupNode *parent = nullptr;
  PhVector2f position{0.0f, 0.0f};
  float width = 0.0f;
  bool collapsed = false;
  bool paramsVisible = true;
  bool previewVisible = false;
  std::string previewPort;
  PhGraphExecutionPolicy executionPolicy = PhGraphExecutionPolicy::EveryFrame;
  // Rises with every exec pulse this node sends. The value carried is the
  // count, the way every C++ node kind writes one, so a pin that is read as
  // data says how many times it fired.
  uint64_t pulse = 0;
  std::vector<std::shared_ptr<PhGraphPort>> ports;
  // Ports the bound script class asked for, by id. Kept so dropping the script
  // takes its ports with it and leaves a native node's own alone.
  std::vector<std::string> scriptPortIds;
  // The pins that are there for a hole in one of the node's texts.
  std::vector<std::string> holes;
  // The pins of holes no longer in the text, kept with their wires for the
  // name coming back: an undo, or a name half typed.
  std::map<std::string, std::shared_ptr<PhGraphPort>> formerHoles;
  // What each property pin last wrote, by the pin's revision.
  std::map<const PhGraphPort *, uint64_t> appliedPins;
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

bool PhGraphNode::collapsed() const { return _impl->collapsed; }
void PhGraphNode::setCollapsed(bool collapsed) {
  if (_impl->collapsed == collapsed)
    return;
  _impl->collapsed = collapsed;
  notifyPropertyChanged("collapsed");
}

bool PhGraphNode::paramsVisible() const { return _impl->paramsVisible; }
void PhGraphNode::setParamsVisible(bool visible) {
  if (_impl->paramsVisible == visible)
    return;
  _impl->paramsVisible = visible;
  notifyPropertyChanged("paramsVisible");
}

bool PhGraphNode::previewVisible() const { return _impl->previewVisible; }
void PhGraphNode::setPreviewVisible(bool visible) {
  if (_impl->previewVisible == visible)
    return;
  _impl->previewVisible = visible;
  notifyPropertyChanged("previewVisible");
}

const std::string &PhGraphNode::previewPort() const {
  return _impl->previewPort;
}
void PhGraphNode::setPreviewPort(const std::string &port) {
  if (_impl->previewPort == port)
    return;
  _impl->previewPort = port;
  notifyPropertyChanged("previewPort");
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
  _impl->appliedPins.erase(port);
  if (_impl->graph)
    _impl->graph->forgetPulses(port);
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
      _impl->appliedPins.erase(port);
      if (_impl->graph)
        _impl->graph->forgetPulses(port);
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

std::shared_ptr<PhGraphRun> PhGraphNode::run() const {
  if (const auto *task = PhGraphTaskNode::taskAround(*this))
    return task->taskRun();
  return _impl->graph ? _impl->graph->run() : nullptr;
}

void PhGraphNode::setGraph(PhGraphScene *graph) {
  if (_impl->graph && _impl->graph != graph)
    for (const auto &port : _impl->ports)
      _impl->graph->forgetPulses(port.get());
  _impl->graph = graph;
  // Kept when it leaves (see PhNode3d::setScene).
  if (const PhScene *scene = graph) {
    setAffinity(scene);
    for (const auto &port : _impl->ports)
      port->setAffinity(scene);
  }
}

PhGroupNode *PhGraphNode::getParent() const { return _impl->parent; }
void PhGraphNode::setParent(PhGroupNode *parent) { _impl->parent = parent; }

bool PhGraphNode::isLockedInHierarchy() const {
  if (isLocked())
    return true;
  for (const PhGroupNode *group = getParent(); group;
       group = group->getParent())
    if (!group->ownsContents())
      return true;
  return false;
}

bool PhGraphNode::trigger(const std::string &name) {
  PhGraphPort *port = findOutput(name);
  if (!port || !port->isExec())
    return false;
  port->setValue(++_impl->pulse);
  if (auto *graph = getGraph())
    graph->routePulses(*this);
  return true;
}

void PhGraphNode::syncHoles(const std::vector<std::string_view> &texts) {
  std::vector<std::string> wanted;
  for (const auto text : texts)
    for (auto &name : PhTextTemplate::names(text))
      if (std::find(wanted.begin(), wanted.end(), name) == wanted.end())
        wanted.push_back(std::move(name));
  std::erase_if(_impl->holes, [&](const std::string &name) {
    if (std::find(wanted.begin(), wanted.end(), name) != wanted.end())
      return false;
    if (auto *port = findInput(name))
      _impl->formerHoles[name] = detachPort(port);
    return true;
  });
  for (const auto &name : wanted)
    if (!findInput(name)) {
      if (auto former = _impl->formerHoles.extract(name))
        addPort(std::move(former.mapped()));
      else
        addInput(name, "any");
      _impl->holes.push_back(name);
    }
}

std::string PhGraphNode::filled(std::string_view text,
                                PhTextEncoding encoding) const {
  return PhTextTemplate::fill(
      text,
      [this](const std::string &name) {
        const PhGraphPort *port = findInput(name);
        return port ? port->value() : PhVariant();
      },
      encoding);
}

std::string PhGraphNode::textOr(const std::string &input, std::string_view text,
                                PhTextEncoding encoding) const {
  const PhGraphPort *port = findInput(input);
  const std::string given = port ? phValueText(port->value()) : std::string();
  return given.empty() ? filled(text, encoding) : given;
}

// The node's evaluation. Nothing by itself -- a node kind does the work, and a
// script may do it instead of writing a C++ node at all.
//
// A script's ports are plain members: what arrived on an input port is put on
// the object before process() runs, and what process() left on an output member
// is put on the port after. So a script reads and writes them the way it reads
// and writes anything else, and the graph is what moves the values.
void PhGraphNode::syncScriptInputs() {
  const PhScriptClass *cls = scriptClassOf(*this);
  PhScriptHost *host = scriptHost();
  PhScriptInstance *instance = host ? host->scriptInstance() : nullptr;
  if (!cls || !instance)
    return;

  for (const PhScriptPort &declared : cls->ports) {
    if (declared.exec || declared.output)
      continue;
    const PhGraphPort *port = findInput(declared.name);
    if (!port)
      continue;
    // An unconnected input has nothing on it, and the member keeps the value
    // the class declared rather than being cleared to nothing.
    const PhVariant &value = port->value();
    instance->set(declared.name,
                  value.isValid() ? value : declared.defaultValue);
  }
}

void PhGraphNode::syncScriptOutputs() {
  const PhScriptClass *cls = scriptClassOf(*this);
  PhScriptHost *host = scriptHost();
  PhScriptInstance *instance = host ? host->scriptInstance() : nullptr;
  if (!cls || !instance)
    return;

  for (const PhScriptPort &declared : cls->ports) {
    if (declared.exec || !declared.output)
      continue;
    if (PhGraphPort *port = findOutput(declared.name))
      port->setValue(instance->get(declared.name));
  }
}

void PhGraphNode::process() {
  syncScriptInputs();
  phCallScriptHook(this, "process");
  syncScriptOutputs();
}

void PhGraphNode::onScriptClassChanged() {
  // A node whose script went missing keeps everything it had.
  //
  // The class is gone but the node is not: its script asset was deleted or its
  // file stopped compiling, and stripping the pins here would take the wires
  // with them -- so undoing the delete, or fixing the typo, would give back a
  // node wired to nothing. The node says it is broken instead (scriptMissing),
  // and comes back whole when the class does.
  //
  // Told apart from a script that was *removed*: that host has no source left
  // to run, so nothing is missing and the pins were the class's to take.
  if (const PhScriptHost *host = scriptHost();
      host && host->scriptMissing() && !_impl->scriptPortIds.empty())
    return;

  const PhScriptClass *cls = scriptClassOf(*this);

  std::vector<std::string> syncedIds;
  for (const PhScriptPort &declared :
       cls ? cls->ports : std::vector<PhScriptPort>{}) {
    const auto direction = declared.output ? PhGraphPortDirection::Output
                                           : PhGraphPortDirection::Input;
    const auto kind =
        declared.exec ? PhGraphPortKind::Exec : PhGraphPortKind::Data;
    const std::string dataType =
        declared.exec
            ? "exec"
            : (declared.dataType.empty() ? portDataTypeOf(declared.type)
                                         : declared.dataType);

    // Adopted rather than rebuilt: the port id is what a connection refers to
    // and what the scene file saved, so a member that kept its name keeps its
    // wires through a reload -- and through the load that rebuilt the node from
    // the file in the first place.
    PhGraphPort *port =
        declared.output ? findOutput(declared.name) : findInput(declared.name);
    if (!port)
      port = declared.output ? addOutput(declared.name, dataType, kind)
                             : addInput(declared.name, dataType, kind);
    port->setDirection(direction);
    port->setKind(kind);
    port->setDataType(dataType);
    syncedIds.push_back(port->getId());
  }

  // What the class no longer declares. For a scripted node that is every other
  // port -- the class is the whole shape of it. For a node that just lost its
  // script it is the ones the script had asked for, and a native kind's own
  // ports stay where its constructor put them.
  std::vector<PhGraphPort *> stale;
  for (PhGraphPort *port : getAllPorts()) {
    if (std::ranges::find(syncedIds, port->getId()) != syncedIds.end())
      continue;
    if (cls || std::ranges::find(_impl->scriptPortIds, port->getId()) !=
                   _impl->scriptPortIds.end())
      stale.push_back(port);
  }
  for (PhGraphPort *port : stale) {
    if (PhGraphContainer *container = owningContainer())
      for (PhGraphConnection *conn : container->connectionsForNode(this))
        if (conn->fromPort() == port || conn->toPort() == port)
          container->removeConnection(conn);
    removePort(port);
  }

  // A class that declares an exec input is asking to be run when something
  // pulses it, not every frame -- which is what a C++ node kind says in its
  // constructor. Derived rather than configured, and only from the default: a
  // policy the author chose is theirs.
  if (cls && _impl->executionPolicy == PhGraphExecutionPolicy::EveryFrame &&
      std::ranges::any_of(cls->ports, [](const PhScriptPort &port) {
        return port.exec && !port.output;
      }))
    setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  _impl->scriptPortIds = std::move(syncedIds);
  if (cls || !stale.empty())
    notifyPropertyChanged("ports");
}

PhGraphContainer *PhGraphNode::owningContainer() const {
  if (_impl->parent)
    return &_impl->parent->container();
  return _impl->graph ? &_impl->graph->rootContainer() : nullptr;
}

PhGraphNode *PhGraphNode::wiredInto(const std::string &input) const {
  const PhGraphPort *port = findInput(input);
  PhGraphContainer *container = owningContainer();
  if (!port || !container)
    return nullptr;
  for (const auto *connection : container->connectionsForNode(this))
    if (connection->toPort() == port && connection->fromPort())
      return connection->fromPort()->getNode();
  return nullptr;
}

namespace {
// A property of `node` that can be written, and its type.
PhPropertyInfo *writableProperty(const PhGraphNode &node,
                                 const std::string &name) {
  PhTypeInfo *type = node.getTypeInfo();
  void *object = const_cast<PhGraphNode *>(&node);
  PhPropertyInfo *property =
      type ? type->findProperty(name, object, &object) : nullptr;
  return property && !property->isReadOnly() ? property : nullptr;
}
} // namespace

bool PhGraphNode::canExposeProperty(const std::string &property) const {
  return writableProperty(*this, property) && !findPortByName(property);
}

PhGraphPort *PhGraphNode::exposeProperty(const std::string &property) {
  PhPropertyInfo *info = writableProperty(*this, property);
  if (!info || findPortByName(property))
    return nullptr;
  // A reference arrives as an id and an enum as its name, so their pins take
  // anything; the rest are what their type says.
  const bool byText =
      info->hasMetadata(PhMeta::RefType) || info->hasMetadata(PhMeta::Enum);
  PhGraphPort *pin =
      addInput(property, byText ? "any" : portDataTypeOf(info->getType()));
  pin->setDrivesProperty(property);
  return pin;
}

PhGraphPort *PhGraphNode::propertyPin(const std::string &property) const {
  for (const auto &p : _impl->ports)
    if (p->isInput() && p->drivesProperty() == property)
      return p.get();
  return nullptr;
}

void PhGraphNode::applyPropertyPins() {
  PhGraphContainer *container = nullptr;
  for (const auto &p : _impl->ports) {
    if (p->drivesProperty().empty() || !p->isInput())
      continue;
    if (!container && !(container = owningContainer()))
      return;
    uint64_t &applied = _impl->appliedPins[p.get()];
    if (applied == p->revision() || !p->value().isValid())
      continue;
    // Only while wired: a pin's value is saved with the graph, and a pin
    // that was unwired must not go on overriding what is set by hand.
    bool wired = false;
    for (const auto *connection : container->connectionsForNode(this))
      wired = wired || connection->toPort() == p.get();
    if (!wired)
      continue;
    applied = p->revision();
    PhPropertyEditSession::applyDirect(this, p->drivesProperty(), p->value());
  }
}

bool PhGraphNode::needsGraphTick() const { return false; }

bool PhGraphNode::startsRun() const {
  return PhTypeChain::metadataBool(getTypeInfo(), PhMeta::StartsRuns, false);
}

PhGraphNode::TriggerRole PhGraphNode::triggerRole() const {
  const PhGraphScene *graph = getGraph();
  if (!graph || graph->execution() != PhGraphExecution::PerEvent)
    return TriggerRole::Plays;
  // A keeper (PhGraphRunServer) has a run too: it must not take events
  // either, or each would be taken twice.
  return graph->run() ? TriggerRole::GivesEvent : TriggerRole::StartsRuns;
}

std::string
PhGraphNode::startRunFor(const PhVariant &event,
                         std::shared_ptr<PhGraphRunHandoff> handoff) {
  auto *runs = PhEngine::getInstance().findSubsystem<PhGraphRunServer>();
  const PhGraphScene *graph = getGraph();
  if (!runs || !graph)
    return {};
  return runs->startGraph(*graph, *this, event, std::move(handoff));
}

std::string PhGraphNode::failureMessage() const {
  const PhGraphPort *error = findOutput("error");
  const std::string said = error ? phValueText(error->value()) : std::string();
  return said.empty() ? "failed" : said;
}

PH_REGISTRATION {
  PhType<PhGraphNode>("GraphNode")
      .module("SceneGraph")
      .constructor<>()
      .constructor<const std::string &>()
      .scriptable()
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
          "collapsed", [](const PhGraphNode &n) { return n.collapsed(); },
          [](PhGraphNode &n, bool v) { n.setCollapsed(v); })
      .property(
          "paramsVisible",
          [](const PhGraphNode &n) { return n.paramsVisible(); },
          [](PhGraphNode &n, bool v) { n.setParamsVisible(v); })
      .property(
          "previewVisible",
          [](const PhGraphNode &n) { return n.previewVisible(); },
          [](PhGraphNode &n, bool v) { n.setPreviewVisible(v); })
      .property(
          "previewPort", [](const PhGraphNode &n) { return n.previewPort(); },
          [](PhGraphNode &n, const std::string &v) { n.setPreviewPort(v); })
      // The node's kind decides it (its constructor, a script's ports), so it
      // is not saved: a saved one would outlive a change to the kind.
      .readonly_property("executionPolicy",
                         [](const PhGraphNode &n) {
                           return static_cast<int>(n.executionPolicy());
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
      .method("trigger", &PhGraphNode::trigger)
      .params({"name"})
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
