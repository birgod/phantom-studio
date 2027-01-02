#include "graph/PhGraph.hpp"

#include "PhEngine.hpp"
#include "audio/PhAudioBuffer.hpp"
#include "core/PhLog.hpp"
#include "core/PhString.hpp"
#include "expression/PhExpressionRunner.hpp"
#include "graph/PhContainerNode.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphAudioPreview.hpp"
#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhGraphExecutor.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphRun.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/nodes/flow/PhForEachNode.hpp"
#include "graph/nodes/flow/PhStateMachineNode.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "graph/nodes/graph/PhGraphPartNode.hpp"
#include "graph/run/PhGraphLibrary.hpp"
#include "graph/run/PhGraphRunServer.hpp"
#include "graph/run/PhGraphSession.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/graph/PhShaderFunctionResource.hpp"
#include "serialization/PhArchive.hpp"

#include <algorithm>
#include <chrono>
#include <functional>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace {

// Depth-first walk over a container and every nested group container.
void forEachContainer(PhGraphContainer &container,
                      const std::function<void(PhGraphContainer &)> &fn) {
  fn(container);
  for (auto *node : container.nodes())
    if (auto *group = dynamic_cast<PhContainerNode *>(node))
      forEachContainer(group->container(), fn);
}

std::shared_ptr<PhGraphNode> constructGraphNode(const std::string &typeName) {
  PhTypeInfo *type = PhTypeRegistry::findType(typeName);
  PhTypeInfo *base = PhTypeRegistry::findType("GraphNode");
  if (!type || !base || type->isAbstract() || !type->isDerivedFrom(base) ||
      type->constructorCount() == 0)
    return nullptr;

  PhCreateResult result = type->tryCreate();
  if (!result.success)
    return nullptr;

  return PhVariantCast::convert<std::shared_ptr<PhGraphNode>>(result.value)
      .value_or(nullptr);
}

std::string lowerText(std::string text) {
  for (char &ch : text)
    ch = PhString::toAsciiLower(ch);
  return text;
}

PhArchive::Format archiveFormatForName(const std::string &name) {
  const std::string format = lowerText(name);
  if (format == "toml" || format.ends_with(".toml"))
    return PhArchive::Format::TOML;
  if (format == "json" || format.ends_with(".json"))
    return PhArchive::Format::JSON;
  if (format == "xml" || format.ends_with(".xml"))
    return PhArchive::Format::XML;
  return PhArchive::Format::YAML;
}

bool isConstructibleGraphNodeType(PhTypeInfo *type) {
  PhTypeInfo *base = PhTypeRegistry::findType("GraphNode");
  return type && base && !type->isAbstract() && type->isDerivedFrom(base) &&
         type->constructorCount() > 0;
}

// Resolved through the base-class chain, so a node subclass inherits its
// base's grouping unless it declares its own.
std::string nodeTypeCategory(PhTypeInfo *type) {
  std::string category = type ? type->inheritedMeta(PhMeta::Category) : "";
  return category.empty() ? "Other" : category;
}

PhVariant portDescriptor(const PhGraphPort *port) {
  std::map<std::string, PhVariant> item;
  if (!port)
    return std::make_shared<std::map<std::string, PhVariant>>(std::move(item));
  item["id"] = port->id();
  item["name"] = port->name();
  item["dataType"] = port->dataType();
  item["direction"] =
      port->isInput() ? std::string("input") : std::string("output");
  item["kind"] = port->isExec() ? std::string("exec") : std::string("data");
  item["allowsMultiple"] = port->allowsMultipleConnections();
  return std::make_shared<std::map<std::string, PhVariant>>(std::move(item));
}

std::vector<PhVariant>
portDescriptors(const std::vector<PhGraphPort *> &ports) {
  std::vector<PhVariant> result;
  result.reserve(ports.size());
  for (auto *port : ports)
    result.push_back(portDescriptor(port));
  return result;
}

} // namespace

struct PhGraph::Impl {
  PhGraphContainer container;
  PhGraphExecutor executor{container};
  // The run it is when it is a Graph's instance a run steps (beginSession).
  PhGraphSession session{container, executor};
  std::string family;
  std::string extraFamily;
  std::string insideFamily;
  bool ending = false;
  double time = 0.0;
  uint64_t frameIndex = 0;
  PhExpressionRunner expressions;
  PhGraphExecution execution = PhGraphExecution::Continuous;
  std::shared_ptr<PhGraphRun> run;
  // PhGraphLibrary::revision as the parts were last brought up to date.
  uint64_t partsRevision = 0;
  bool partsWaiting = false;

  // Whether `node` plays: all of them, but in a OneShot graph that is open
  // only the ones whose events start runs.
  bool plays(const PhGraphNode &node) const {
    return execution != PhGraphExecution::OneShot || run || node.startsRun();
  }
  std::function<void(const PhVariant &)> trial;

  std::function<void()> wake;

  // By port id: see audioPreview().
  std::unordered_map<std::string, PhGraphAudioPreview> audioPreviews;
};

PhGraph::PhGraph() : _impl(std::make_unique<Impl>()) {
  // Its own until whoever holds it says otherwise.
  setAffinity(this);
}

PhGraph::~PhGraph() {
  if (isStarted())
    stopNode();
  if (isLoaded())
    unloadNode();
}

PhGraphContainer &PhGraph::rootContainer() { return _impl->container; }
const PhGraphContainer &PhGraph::rootContainer() const {
  return _impl->container;
}

PhGraphContainer *PhGraph::containerForGroup(const std::string &groupId) {
  if (groupId.empty())
    return &_impl->container;
  if (auto *group = dynamic_cast<PhContainerNode *>(findNodeRecursive(groupId)))
    return &group->container();
  return nullptr;
}

PhGraphNode *PhGraph::addNodeToGroup(const std::string &groupId,
                                     std::shared_ptr<PhGraphNode> node) {
  if (groupId.empty())
    return addNode(std::move(node));
  if (auto *group = dynamic_cast<PhContainerNode *>(findNodeRecursive(groupId)))
    return group->addNode(std::move(node));
  return nullptr;
}

std::shared_ptr<PhGraphNode>
PhGraph::detachNodeFromGroup(const std::string &groupId, PhGraphNode *node) {
  if (groupId.empty())
    return detachNode(node);
  if (auto *group = dynamic_cast<PhContainerNode *>(findNodeRecursive(groupId)))
    return group->detachNode(node);
  return nullptr;
}

void PhGraph::removeNodeFromGroup(const std::string &groupId,
                                  PhGraphNode *node) {
  if (groupId.empty()) {
    removeNode(node);
    return;
  }
  if (auto *group = dynamic_cast<PhContainerNode *>(findNodeRecursive(groupId)))
    group->removeNode(node);
}

PhGraphNode *PhGraph::addNode(std::shared_ptr<PhGraphNode> node) {
  if (!node)
    return nullptr;
  auto *raw = node.get();
  raw->setGraph(this);
  raw->setParent(nullptr);
  if (isLoaded())
    raw->loadNode();
  if (isStarted() && _impl->plays(*raw))
    raw->startNode();
  _impl->container.addNode(std::move(node));
  return raw;
}

PhGraphNode *PhGraph::createNode(const std::string &typeName) {
  return addNode(constructGraphNode(typeName));
}

PhGraphNode *PhGraph::createNodeInGroup(const std::string &groupId,
                                        const std::string &typeName) {
  return addNodeToGroup(groupId, constructGraphNode(typeName));
}

std::shared_ptr<PhGraphNode> PhGraph::detachNode(PhGraphNode *node) {
  std::shared_ptr<PhGraphNode> owned = _impl->container.detachNode(node);
  if (!owned)
    return nullptr;
  if (owned->isStarted())
    owned->stopNode();
  if (owned->isLoaded())
    owned->unloadNode();
  owned->setGraph(nullptr);
  owned->setParent(nullptr);
  return owned;
}

void PhGraph::removeNode(PhGraphNode *node) {
  _impl->container.removeConnectionsForNode(node);
  detachNode(node); // dropped here -> deleted
}

std::vector<PhGraphNode *> PhGraph::nodes() const {
  return _impl->container.nodes();
}

size_t PhGraph::nodeCount() const { return _impl->container.nodeCount(); }

PhGraphNode *PhGraph::findNode(const std::string &id) const {
  return _impl->container.findNode(id);
}

PhGraphNode *PhGraph::findNodeRecursive(const std::string &id) const {
  PhGraphNode *found = nullptr;
  forEachContainer(_impl->container, [&](PhGraphContainer &c) {
    if (!found)
      if (auto *n = c.findNode(id))
        found = n;
  });
  return found;
}

PhGraphPort *PhGraph::findPort(const std::string &portId) const {
  PhGraphPort *found = nullptr;
  forEachContainer(_impl->container, [&](PhGraphContainer &c) {
    if (!found)
      if (auto *p = c.findPortLocal(portId))
        found = p;
  });
  return found;
}

PhObject *PhGraph::findObjectById(const std::string &id) const {
  if (id.empty())
    return nullptr;
  if (auto *node = findNodeRecursive(id))
    return node;
  return findPort(id);
}

std::vector<PhGraphNode *> PhGraph::allNodesRecursive() const {
  std::vector<PhGraphNode *> out;
  forEachContainer(_impl->container, [&](PhGraphContainer &c) {
    for (auto *n : c.nodes())
      out.push_back(n);
  });
  return out;
}

std::vector<PhGraphConnection *> PhGraph::allConnectionsRecursive() const {
  std::vector<PhGraphConnection *> out;
  forEachContainer(_impl->container, [&](PhGraphContainer &c) {
    for (auto *conn : c.connections())
      out.push_back(conn);
  });
  return out;
}

std::vector<std::string> PhGraph::nodeTypeNames() const {
  std::vector<std::string> names;
  for (auto *type : PhTypeRegistry::allTypes())
    if (isConstructibleGraphNodeType(type) &&
        (takesNode(_impl->family, *type) ||
         (!_impl->extraFamily.empty() &&
          takesNode(_impl->extraFamily, *type)) ||
         (!_impl->insideFamily.empty() &&
          takesNode(_impl->insideFamily, *type))))
      names.push_back(type->name());
  std::ranges::sort(names);
  return names;
}

std::vector<PhVariant> PhGraph::nodeTypeCatalog() const {
  std::vector<PhVariant> catalog;
  for (const auto &typeName : nodeTypeNames()) {
    auto description = describeNodeType(typeName);
    if (!description.empty())
      catalog.emplace_back(std::make_shared<std::map<std::string, PhVariant>>(
          std::move(description)));
  }
  return catalog;
}

std::map<std::string, PhVariant>
PhGraph::describeNodeType(const std::string &typeName) const {
  std::map<std::string, PhVariant> result;
  PhTypeInfo *type = PhTypeRegistry::findType(typeName);
  if (!isConstructibleGraphNodeType(type))
    return result;

  result["typeName"] = type->name();
  result["category"] = nodeTypeCategory(type);
  result["abstract"] = type->isAbstract();
  result["constructible"] = true;
  result["constructorCount"] = static_cast<int64_t>(type->constructorCount());

  if (auto node = constructGraphNode(typeName)) {
    result["name"] = node->name();
    result["inputCount"] = static_cast<int64_t>(node->inputCount());
    result["outputCount"] = static_cast<int64_t>(node->outputCount());
    result["portCount"] = static_cast<int64_t>(node->portCount());
    result["inputs"] = std::make_shared<std::vector<PhVariant>>(
        portDescriptors(node->inputs()));
    result["outputs"] = std::make_shared<std::vector<PhVariant>>(
        portDescriptors(node->outputs()));
  } else {
    result["name"] = type->name();
    result["inputCount"] = int64_t(0);
    result["outputCount"] = int64_t(0);
    result["portCount"] = int64_t(0);
    result["inputs"] = std::make_shared<std::vector<PhVariant>>();
    result["outputs"] = std::make_shared<std::vector<PhVariant>>();
  }

  return result;
}

bool PhGraph::canConnect(const PhGraphPort *from, const PhGraphPort *to) const {
  return PhGraphContainer::canConnect(from, to);
}

PhGraphConnection *PhGraph::connect(PhGraphPort *from, PhGraphPort *to) {
  return _impl->container.connect(from, to);
}

PhGraphConnection *PhGraph::connectByPortIds(const std::string &fromPortId,
                                             const std::string &toPortId) {
  return connect(findPort(fromPortId), findPort(toPortId));
}

PhGraphConnection *PhGraph::connectByPortNames(PhGraphNode *fromNode,
                                               const std::string &fromPortName,
                                               PhGraphNode *toNode,
                                               const std::string &toPortName) {
  if (!fromNode || !toNode)
    return nullptr;
  return connect(fromNode->findOutput(fromPortName),
                 toNode->findInput(toPortName));
}

PhGraphConnection *
PhGraph::addConnection(std::shared_ptr<PhGraphConnection> conn) {
  return _impl->container.addConnection(std::move(conn));
}

std::shared_ptr<PhGraphConnection>
PhGraph::detachConnection(PhGraphConnection *conn) {
  return _impl->container.detachConnection(conn);
}

void PhGraph::removeConnection(PhGraphConnection *conn) {
  _impl->container.removeConnection(conn);
}

std::vector<PhGraphConnection *> PhGraph::connections() const {
  return _impl->container.connections();
}

size_t PhGraph::connectionCount() const {
  return _impl->container.connections().size();
}

PhGraphConnection *PhGraph::findConnection(const std::string &id) const {
  for (auto *connection : allConnectionsRecursive())
    if (connection && connection->id() == id)
      return connection;
  return nullptr;
}

std::vector<PhGraphConnection *>
PhGraph::connectionsForNode(const PhGraphNode *node) const {
  return _impl->container.connectionsForNode(node);
}

bool PhGraph::setPortValueById(const std::string &portId, PhVariant value) {
  if (auto *port = findPort(portId)) {
    port->setValue(std::move(value));
    return true;
  }
  return false;
}

PhVariant PhGraph::getPortValueById(const std::string &portId) const {
  if (auto *port = findPort(portId))
    return port->value();
  return {};
}

bool PhGraph::setInputValue(PhGraphNode *node, const std::string &portName,
                            PhVariant value) {
  if (auto *port = node ? node->findInput(portName) : nullptr) {
    port->setValue(std::move(value));
    return true;
  }
  return false;
}

bool PhGraph::setInputValueByNodeId(const std::string &nodeId,
                                    const std::string &portName,
                                    PhVariant value) {
  return setInputValue(findNodeRecursive(nodeId), portName, std::move(value));
}

bool PhGraph::setOutputValue(PhGraphNode *node, const std::string &portName,
                             PhVariant value) {
  if (auto *port = node ? node->findOutput(portName) : nullptr) {
    port->setValue(std::move(value));
    return true;
  }
  return false;
}

bool PhGraph::setOutputValueByNodeId(const std::string &nodeId,
                                     const std::string &portName,
                                     PhVariant value) {
  return setOutputValue(findNodeRecursive(nodeId), portName, std::move(value));
}

PhVariant PhGraph::getInputValue(PhGraphNode *node,
                                 const std::string &portName) const {
  if (auto *port = node ? node->findInput(portName) : nullptr)
    return port->value();
  return {};
}

PhVariant PhGraph::getInputValueByNodeId(const std::string &nodeId,
                                         const std::string &portName) const {
  return getInputValue(findNodeRecursive(nodeId), portName);
}

PhVariant PhGraph::getOutputValue(PhGraphNode *node,
                                  const std::string &portName) const {
  if (auto *port = node ? node->findOutput(portName) : nullptr)
    return port->value();
  return {};
}

PhVariant PhGraph::getOutputValueByNodeId(const std::string &nodeId,
                                          const std::string &portName) const {
  return getOutputValue(findNodeRecursive(nodeId), portName);
}

void PhGraph::rebindConnections() {
  forEachContainer(_impl->container, [&](PhGraphContainer &c) {
    for (auto *node : c.nodes())
      if (auto *group = dynamic_cast<PhContainerNode *>(node))
        group->rebindInterface();
    for (auto *conn : c.connections()) {
      conn->setFromPort(findPort(conn->fromPortId()));
      conn->setToPort(findPort(conn->toPortId()));
    }
    for (auto *node : c.nodes())
      if (auto *part = dynamic_cast<PhGraphPartNode *>(node))
        part->dropAbsentPins();
  });
}

const std::string &PhGraph::family() const { return _impl->family; }
void PhGraph::setFamily(const std::string &family) { _impl->family = family; }

const std::string &PhGraph::extraFamily() const { return _impl->extraFamily; }
void PhGraph::setExtraFamily(const std::string &family,
                             const std::string &inside) {
  _impl->extraFamily = family;
  _impl->insideFamily = inside;
}

bool PhGraph::takesNode(const std::string &family, const PhTypeInfo &type) {
  const std::string families = type.inheritedMeta(PhMeta::GraphFamily);
  if (families == "*")
    return true;
  if (families.empty() || family.empty())
    return families == family;
  // Of shader nodes of every kind: which graph it goes into says what is out
  // of place.
  if (family == PhShaderFunctionResource::kFamily)
    return !type.inheritedMeta(PhMeta::WholeGraph);
  std::istringstream words(families);
  return std::ranges::find(std::istream_iterator<std::string>(words),
                           std::istream_iterator<std::string>(),
                           family) != std::istream_iterator<std::string>();
}

PhGraphExecution PhGraph::execution() const { return _impl->execution; }

void PhGraph::setExecution(PhGraphExecution execution) {
  if (_impl->execution == execution)
    return;
  _impl->execution = execution;
  if (isStarted())
    for (auto *node : _impl->container.nodes()) {
      if (_impl->plays(*node) && !node->isStarted())
        node->startNode();
      else if (!_impl->plays(*node) && node->isStarted())
        node->stopNode();
    }
  notifyPropertyChanged("execution");
}

void PhGraph::setTrial(std::function<void(const PhVariant &input)> trial) {
  _impl->trial = std::move(trial);
}

bool PhGraph::isModel() const { return _impl->trial != nullptr; }

void PhGraph::beginRun(std::shared_ptr<PhGraphRun> run) {
  _impl->run = std::move(run);
  _impl->executor.setRun(_impl->run);
}

const std::shared_ptr<PhGraphRun> &PhGraph::run() const {
  return _impl->run ? _impl->run : _impl->session.run();
}

const PhGraphRunInfo &PhGraph::sessionInfo() const {
  return _impl->session.info();
}

bool PhGraph::isIdle() const {
  return !hasPulses() &&
         std::ranges::none_of(phNodesSteppedWith(_impl->container),
                              &PhGraphNode::needsGraphTick);
}

bool PhGraph::hasPulses() const { return _impl->executor.hasPulses(); }

void PhGraph::process() {
  if (_impl->execution != PhGraphExecution::OneShot || _impl->run) {
    _impl->executor.processAll();
    return;
  }
  // Open, it only listens: a trigger that takes events starts a run for each
  // (PhGraphNode::startRunFor) and fires nothing here.
  for (auto *node : _impl->container.nodes())
    if (node->isStarted() && node->startsRun() &&
        node->executionPolicy() == PhGraphExecutionPolicy::EveryFrame)
      node->process();
}

void PhGraph::refreshParts() {
  if (isStepping()) {
    _impl->partsWaiting = true;
    return;
  }
  _impl->partsWaiting = false;
  // A run goes by what it started with.
  if (_impl->run)
    return;
  const auto refreshIn = [](auto &self, PhGraphContainer &container) -> void {
    for (auto *node : container.nodes()) {
      if (auto *part = dynamic_cast<PhGraphPartNode *>(node);
          part && part->refresh())
        continue;
      if (auto *group = dynamic_cast<PhContainerNode *>(node))
        self(self, group->container());
    }
  };
  refreshIn(refreshIn, _impl->container);
}

void PhGraph::forgetPulses(const PhGraphPort *port) {
  if (auto *around = port->node()
                         ? PhStartableNode::startableAround(*port->node())
                         : nullptr)
    around->executor().forgetPulses(port);
  else
    _impl->executor.forgetPulses(port);
}

bool PhGraph::isStepping() const {
  return _impl->ending || _impl->executor.isStepping();
}

void PhGraph::routePulses(PhGraphNode &node) {
  // Those of a part that runs apart go on in its next step: it may be anywhere
  // in this one.
  if (auto *around = PhStartableNode::startableAround(node)) {
    if (around->isGoing())
      around->executor().notePulses(node);
    return;
  }
  _impl->executor.routePulses(node);
}

void PhGraph::readInputs(PhGraphNode &node) {
  _impl->executor.readInputs(node);
}

double PhGraph::startMoment() { return _impl->executor.startMoment(); }

std::string PhGraph::beginSession(const PhVariant &input,
                                  std::shared_ptr<PhGraphRun> run) {
  PhGraphInputNode *start = nullptr;
  for (auto *node : _impl->container.nodes())
    if (!start)
      start = dynamic_cast<PhGraphInputNode *>(node);
  const std::string why =
      _impl->session.begin(start, input, name(), nullptr, std::move(run));
  if (why.empty())
    start->startRun(input);
  return why;
}

PhVariant PhGraph::sessionOutputs() const { return _impl->session.outputs(); }

void PhGraph::endSession(PhGraphRunState state, const std::string &why) {
  _impl->session.stop(state, why);
}

void PhGraph::processNode(PhGraphNode *node) {
  if (auto *input = dynamic_cast<PhGraphInputNode *>(node);
      input && _impl->trial && input->parent() == nullptr) {
    _impl->trial(phValueFromJson(input->sample()).value_or(PhVariant()));
    return;
  }
  if (node && _impl->execution == PhGraphExecution::OneShot && !_impl->run) {
    if (auto *runs = PhEngine::instance().findSubsystem<PhGraphRunServer>();
        runs && node->startsRun())
      runs->startGraph(*this, *node);
    return;
  }
  if (!node)
    return;
  if (auto *around = PhStartableNode::startableAround(*node)) {
    if (around->isGoing())
      around->executor().processNode(node);
    return;
  }
  // What is in a For Each has its turn with an item, and none without.
  if (PhContainerNode::apartAround(*node))
    return;
  if (auto *input = dynamic_cast<PhGraphInputNode *>(node);
      input && !_impl->run && input->parent() == nullptr) {
    input->startRun({}); // nothing else starts one that goes on
    return;
  }
  // To run a node that is a graph with an end is to start it.
  if (auto *part = dynamic_cast<PhGraphPartNode *>(node);
      part && part->runsApart())
    part->pulse("start");
  else if (auto *each = dynamic_cast<PhForEachNode *>(node))
    each->findInput("start")->receivePulse();
  else if (auto *machine = dynamic_cast<PhStateMachineNode *>(node))
    machine->findInput("start")->receivePulse();
  _impl->executor.processNode(node);
}

int64_t PhGraph::processUntilIdle(int64_t maxTicks, int64_t sleepMilliseconds) {
  if (maxTicks <= 0)
    return 0;

  int64_t ticks = 0;
  for (; ticks < maxTicks; ++ticks) {
    process();

    if (std::ranges::none_of(allNodesRecursive(),
                             &PhGraphNode::needsGraphTick)) {
      ++ticks;
      break;
    }

    if (sleepMilliseconds > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(sleepMilliseconds));
    }
  }
  return ticks;
}

std::string PhGraph::dumpArchive(const std::string &format) const {
  return PhGraphArchive::saveGraph(*this).dump(archiveFormatForName(format));
}

bool PhGraph::loadArchiveText(const std::string &text,
                              const std::string &format) {
  bool ok = false;
  PhArchive archive = PhArchive::parse(text, archiveFormatForName(format), &ok);
  return ok && PhGraphArchive::loadGraph(*this, archive);
}

void PhGraph::setWake(std::function<void()> wake) {
  _impl->wake = std::move(wake);
}

const std::function<void()> &PhGraph::wake() const { return _impl->wake; }

std::vector<PhObject *> PhGraph::collectObjects() const {
  std::vector<PhObject *> out;
  for (auto *n : allNodesRecursive())
    out.push_back(n);
  return out;
}

void PhGraph::onLoad() {
  for (auto *n : _impl->container.nodes())
    n->loadNode();
}
void PhGraph::onUnload() {
  for (auto *n : _impl->container.nodes())
    n->unloadNode();
}
void PhGraph::onStart() {
  _impl->executor.startOver();
  _impl->time = 0.0;
  _impl->frameIndex = 0;
  _impl->expressions.start([this] { return collectObjects(); });
  for (auto *n : _impl->container.nodes())
    if (_impl->plays(*n))
      n->startNode();
}

bool PhGraph::isAnyGoing() const {
  return _impl->session.isGoing() ||
         std::ranges::any_of(
             phNodesSteppedWith(_impl->container), [](const auto *node) {
               const auto *part = dynamic_cast<const PhContainerNode *>(node);
               return part && part->isGoing();
             });
}

void PhGraph::endGoing() {
  if (_impl->session.isGoing()) {
    _impl->session.stop(PhGraphRunState::Stopped);
    return;
  }
  // What they fire as they end starts nothing new.
  _impl->executor.holdPulses();
  for (auto *node : phNodesSteppedWith(_impl->container))
    if (auto *part = dynamic_cast<PhContainerNode *>(node))
      part->cancel();
}

void PhGraph::endGoingAndWait() {
  if (!isAnyGoing())
    return;
  _impl->ending = true;
  endGoing();
  // At the pace of a frame: a clean-up watches what it moves.
  auto last = std::chrono::steady_clock::now();
  for (double due = 0.0; isAnyGoing();) {
    onUpdate(due);
    if (!isAnyGoing())
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const auto now = std::chrono::steady_clock::now();
    due = std::chrono::duration<double>(now - last).count();
    last = now;
  }
  _impl->ending = false;
}

void PhGraph::onStop() {
  endGoingAndWait();
  for (auto *n : _impl->container.nodes())
    n->stopNode();
  _impl->expressions.stop();
  _impl->executor.reset();
}
void PhGraph::previewExpressions() {
  _impl->expressions.preview([this] { return collectObjects(); });
}
bool PhGraph::settleLinks(bool ifOthersChanged) {
  return _impl->expressions.settle([this] { return collectObjects(); },
                                   ifOthersChanged);
}
std::vector<PhLinkEdit> PhGraph::takeLinkEdits() {
  return _impl->expressions.takeEdits();
}
void PhGraph::onUpdate(double deltaTime) {
  if (!_impl->run)
    if (auto *runs = PhEngine::instance().findSubsystem<PhGraphRunServer>()) {
      const uint64_t revision = runs->library().revision();
      if (_impl->partsWaiting || revision != _impl->partsRevision)
        refreshParts();
      _impl->partsRevision = revision;
    }
  for (auto *n : _impl->container.nodes())
    n->updateNode(deltaTime);
  _impl->time += deltaTime;
  // What a node is set to is current before it runs.
  _impl->expressions.step([this] { return collectObjects(); }, deltaTime);
  if (_impl->execution == PhGraphExecution::OneShot && !_impl->run) {
    process();
    return;
  }
  _impl->executor.update(
      PhGraphFrameContext{deltaTime, _impl->time, _impl->frameIndex++});
  if (_impl->session.settle(deltaTime) &&
      _impl->session.info().state != PhGraphRunState::Failed)
    PH_LOG_INFO("{} {} after {:.1f} s", name(),
                _impl->session.info().state == PhGraphRunState::Succeeded
                    ? "finished"
                    : "was stopped",
                _impl->session.info().duration);
  recordAudioPreviews(deltaTime);
}

const PhGraphAudioPreview *
PhGraph::audioPreview(const std::string &portId) const {
  const auto it = _impl->audioPreviews.find(portId);
  return it != _impl->audioPreviews.end() ? &it->second : nullptr;
}

void PhGraph::recordAudioPreviews(double deltaTime) {
  // A pin whose value is momentarily empty (a microphone with nothing new
  // this tick) keeps its waveform, and goes on drawing what it was given;
  // only a closed preview loses it.
  std::unordered_set<std::string> open;
  forEachContainer(_impl->container, [&](PhGraphContainer &c) {
    for (auto *node : c.nodes()) {
      if (!node->previewVisible())
        continue;
      for (auto *port : node->allPorts()) {
        if (port->isExec())
          continue;
        auto block = port->value().getAs<PhAudioBuffer>();
        if (block && block->isValid())
          _impl->audioPreviews[port->id()].append(block);
        else if (!_impl->audioPreviews.contains(port->id()))
          continue;
        open.insert(port->id());
      }
    }
  });
  std::erase_if(_impl->audioPreviews,
                [&](const auto &entry) { return !open.contains(entry.first); });
  for (auto &[portId, wave] : _impl->audioPreviews)
    wave.advance(deltaTime);
}

PH_REGISTRATION {
  PhEnum<PhGraphExecution>("GraphExecution")
      .module("Graph")
      .value("Continuous", PhGraphExecution::Continuous)
      .value("OneShot", PhGraphExecution::OneShot);

  PhType<PhGraph>("Graph")
      .module("Graph")
      .constructor<>()
      .base<PhNode>()
      .typeMeta(PhMeta::Description,
                "Nodes linked by wires, and what steps them: what a Graph "
                "Scene, a Graph component or a run plays.")
      .property("execution", &PhGraph::execution, &PhGraph::setExecution)
      .meta(PhMeta::Description,
            "How a Graph Scene plays it. Continuous steps it every frame, "
            "with the latest values: sensors, pictures, sound, robots. OneShot "
            "has each event (a call, a mail, a press of a trigger) run a copy "
            "of it of its own to its end, many at once. A Graph has none: what "
            "plays it decides.")
      .readOnlyProperty("nodes", &PhGraph::nodes)
      .readOnlyProperty(
          "nodeCount",
          [](const PhGraph &g) { return static_cast<int64_t>(g.nodeCount()); })
      .readOnlyProperty("allNodes", &PhGraph::allNodesRecursive)
      .readOnlyProperty("connections", &PhGraph::connections)
      .readOnlyProperty("connectionCount",
                        [](const PhGraph &g) {
                          return static_cast<int64_t>(g.connectionCount());
                        })
      .readOnlyProperty("allConnections", &PhGraph::allConnectionsRecursive)
      .readOnlyProperty("family", &PhGraph::family)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The kind of nodes it is made of: empty for a graph that plays, "
            "\"shader\" for one that is made into a shader.")
      .readOnlyProperty("nodeTypeNames", &PhGraph::nodeTypeNames)
      .readOnlyProperty("nodeTypeCatalog", &PhGraph::nodeTypeCatalog)
      .method("describeNodeType", &PhGraph::describeNodeType)
      .params({"typeName"})
      .method("createNode", &PhGraph::createNode)
      .method("createNodeInGroup", &PhGraph::createNodeInGroup)
      .method("findNode", &PhGraph::findNode)
      .method("findNodeRecursive", &PhGraph::findNodeRecursive)
      .method("findPort", &PhGraph::findPort)
      .method("connect", &PhGraph::connect)
      .method("connectByPortIds", &PhGraph::connectByPortIds)
      .method("connectByPortNames", &PhGraph::connectByPortNames)
      .method("findConnection", &PhGraph::findConnection)
      .method("connectionsForNode", &PhGraph::connectionsForNode)
      .method("setPortValueById", &PhGraph::setPortValueById)
      .params({"portId", "value"})
      .method("getPortValueById", &PhGraph::getPortValueById)
      .params({"portId"})
      .method("setInputValue", &PhGraph::setInputValue)
      .params({"node", "portName", "value"})
      .method("setInputValueByNodeId", &PhGraph::setInputValueByNodeId)
      .params({"nodeId", "portName", "value"})
      .method("setOutputValue", &PhGraph::setOutputValue)
      .params({"node", "portName", "value"})
      .method("setOutputValueByNodeId", &PhGraph::setOutputValueByNodeId)
      .params({"nodeId", "portName", "value"})
      .method("getInputValue", &PhGraph::getInputValue)
      .params({"node", "portName"})
      .method("getInputValueByNodeId", &PhGraph::getInputValueByNodeId)
      .params({"nodeId", "portName"})
      .method("getOutputValue", &PhGraph::getOutputValue)
      .params({"node", "portName"})
      .method("getOutputValueByNodeId", &PhGraph::getOutputValueByNodeId)
      .params({"nodeId", "portName"})
      .method("process", &PhGraph::process)
      .method("processNode", &PhGraph::processNode)
      .params({"node"})
      .method("processUntilIdle", &PhGraph::processUntilIdle)
      .params({"maxTicks", "sleepMilliseconds"})
      .defaults({int64_t(64), int64_t(1)})
      .method("dumpArchive", &PhGraph::dumpArchive)
      .params({"format"})
      .defaults({"yaml"})
      .method("loadArchiveText", &PhGraph::loadArchiveText)
      .params({"text", "format"})
      .defaults({"yaml"});
}
