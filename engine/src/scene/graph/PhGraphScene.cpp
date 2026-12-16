#include "scene/graph/PhGraphScene.hpp"

#include "PhEngine.hpp"
#include "audio/PhAudioBuffer.hpp"
#include "core/PhLog.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeChain.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "scene/graph/PhGraphArchive.hpp"
#include "scene/graph/PhGraphAudioPreview.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphContainer.hpp"
#include "scene/graph/PhGraphExecutor.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphRun.hpp"
#include "scene/graph/PhGraphValue.hpp"
#include "scene/graph/PhGroupNode.hpp"
#include "scene/graph/nodes/flow/PhForEachNode.hpp"
#include "scene/graph/nodes/flow/PhStateNode.hpp"
#include "scene/graph/nodes/graph/PhGraphInputNode.hpp"
#include "scene/graph/nodes/graph/PhGraphOutputNode.hpp"
#include "scene/graph/nodes/graph/PhGraphReferenceNode.hpp"
#include "scene/graph/nodes/time/PhTweenNode.hpp"
#include "scene/graph/run/PhGraphLibrary.hpp"
#include "scene/graph/run/PhGraphRunServer.hpp"
#include "scene/graph/run/PhGraphTask.hpp"
#include "serialization/PhArchive.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace {

// Depth-first walk over a container and every nested group container.
void forEachContainer(PhGraphContainer &container,
                      const std::function<void(PhGraphContainer &)> &fn) {
  fn(container);
  for (auto *node : container.getNodes())
    if (auto *group = dynamic_cast<PhGroupNode *>(node))
      forEachContainer(group->container(), fn);
}

std::shared_ptr<PhGraphNode> constructGraphNode(const std::string &typeName) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("GraphNode");
  if (!type || !base || type->isAbstract() || !type->isDerivedFrom(base) ||
      type->getConstructorCount() == 0)
    return nullptr;

  PhCreateResult result = type->tryCreate();
  if (!result.success)
    return nullptr;

  std::shared_ptr<void> object = result.value.getObjectRef();
  if (!object)
    return nullptr;

  void *nodePtr = type->castTo(object.get(), base);
  if (!nodePtr)
    return nullptr;

  return std::shared_ptr<PhGraphNode>(std::move(object),
                                      static_cast<PhGraphNode *>(nodePtr));
}

std::string lowerText(std::string text) {
  for (char &ch : text)
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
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
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("GraphNode");
  return type && base && !type->isAbstract() && type->isDerivedFrom(base) &&
         type->getConstructorCount() > 0;
}

// Resolved through the base-class chain, so a node subclass inherits its
// base's grouping unless it declares its own.
std::string nodeTypeCategory(PhTypeInfo *type) {
  return PhTypeChain::metadataString(type, PhMeta::Category, "Other");
}

PhVariant portDescriptor(const PhGraphPort *port) {
  std::map<std::string, PhVariant> item;
  if (!port)
    return std::make_shared<std::map<std::string, PhVariant>>(std::move(item));
  item["id"] = port->getId();
  item["name"] = port->getName();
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

struct PhGraphScene::Impl {
  PhGraphContainer container;
  PhGraphExecutor executor{container};
  // An open Task's, started by its Graph Input's button.
  PhGraphTask task{container, executor};
  bool ending = false;
  double sceneTime = 0.0;
  uint64_t frameIndex = 0;
  PhGraphExecution execution = PhGraphExecution::Continuous;
  std::shared_ptr<PhGraphRun> run;
  // PhGraphLibrary::revision as the parts were last brought up to date.
  uint64_t partsRevision = 0;
  bool partsWaiting = false;

  // Whether `node` plays: all of them, but in a PerEvent graph that is open
  // only the ones whose events start runs.
  bool plays(const PhGraphNode &node) const {
    return execution != PhGraphExecution::PerEvent || run || node.startsRun();
  }

  // By port id: see audioPreview().
  std::unordered_map<std::string, PhGraphAudioPreview> audioPreviews;
};

PhGraphScene::PhGraphScene()
    : PhScene(SceneType::SceneGraph), _impl(std::make_unique<Impl>()) {}

PhGraphScene::~PhGraphScene() {
  if (getSceneState() != SceneState::Stopped)
    stop();
  if (isLoaded())
    unload();
}

PhGraphContainer &PhGraphScene::rootContainer() { return _impl->container; }
const PhGraphContainer &PhGraphScene::rootContainer() const {
  return _impl->container;
}

PhGraphContainer *PhGraphScene::containerForGroup(const std::string &groupId) {
  if (groupId.empty())
    return &_impl->container;
  if (auto *group = dynamic_cast<PhGroupNode *>(findNodeRecursive(groupId)))
    return &group->container();
  return nullptr;
}

PhGraphNode *PhGraphScene::addNodeToGroup(const std::string &groupId,
                                          std::shared_ptr<PhGraphNode> node) {
  if (groupId.empty())
    return addNode(std::move(node));
  if (auto *group = dynamic_cast<PhGroupNode *>(findNodeRecursive(groupId)))
    return group->addNode(std::move(node));
  return nullptr;
}

std::shared_ptr<PhGraphNode>
PhGraphScene::detachNodeFromGroup(const std::string &groupId,
                                  PhGraphNode *node) {
  if (groupId.empty())
    return detachNode(node);
  if (auto *group = dynamic_cast<PhGroupNode *>(findNodeRecursive(groupId)))
    return group->detachNode(node);
  return nullptr;
}

void PhGraphScene::removeNodeFromGroup(const std::string &groupId,
                                       PhGraphNode *node) {
  if (groupId.empty()) {
    removeNode(node);
    return;
  }
  if (auto *group = dynamic_cast<PhGroupNode *>(findNodeRecursive(groupId)))
    group->removeNode(node);
}

PhGraphNode *PhGraphScene::addNode(std::shared_ptr<PhGraphNode> node) {
  if (!node)
    return nullptr;
  auto *raw = node.get();
  raw->setGraph(this);
  raw->setParent(nullptr);
  if (isLoaded())
    raw->sceneLoad();
  if (getSceneState() != SceneState::Stopped && _impl->plays(*raw))
    raw->sceneStart();
  _impl->container.addNode(std::move(node));
  return raw;
}

PhGraphNode *PhGraphScene::createNode(const std::string &typeName) {
  return addNode(constructGraphNode(typeName));
}

PhGraphNode *PhGraphScene::createNodeInGroup(const std::string &groupId,
                                             const std::string &typeName) {
  return addNodeToGroup(groupId, constructGraphNode(typeName));
}

std::shared_ptr<PhGraphNode> PhGraphScene::detachNode(PhGraphNode *node) {
  std::shared_ptr<PhGraphNode> owned = _impl->container.detachNode(node);
  if (!owned)
    return nullptr;
  if (owned->isStarted())
    owned->sceneStop();
  if (owned->isLoaded())
    owned->sceneUnload();
  owned->setGraph(nullptr);
  owned->setParent(nullptr);
  return owned;
}

void PhGraphScene::removeNode(PhGraphNode *node) {
  _impl->container.removeConnectionsForNode(node);
  detachNode(node); // dropped here -> deleted
}

std::vector<PhGraphNode *> PhGraphScene::getNodes() const {
  return _impl->container.getNodes();
}

size_t PhGraphScene::getNodeCount() const {
  return _impl->container.getNodeCount();
}

PhGraphNode *PhGraphScene::findNode(const std::string &id) const {
  return _impl->container.findNode(id);
}

PhGraphNode *PhGraphScene::findNodeRecursive(const std::string &id) const {
  PhGraphNode *found = nullptr;
  forEachContainer(_impl->container, [&](PhGraphContainer &c) {
    if (!found)
      if (auto *n = c.findNode(id))
        found = n;
  });
  return found;
}

PhGraphPort *PhGraphScene::findPort(const std::string &portId) const {
  PhGraphPort *found = nullptr;
  forEachContainer(_impl->container, [&](PhGraphContainer &c) {
    if (!found)
      if (auto *p = c.findPortLocal(portId))
        found = p;
  });
  return found;
}

std::vector<PhGraphNode *> PhGraphScene::getAllNodesRecursive() const {
  std::vector<PhGraphNode *> out;
  forEachContainer(_impl->container, [&](PhGraphContainer &c) {
    for (auto *n : c.getNodes())
      out.push_back(n);
  });
  return out;
}

std::vector<PhGraphConnection *>
PhGraphScene::getAllConnectionsRecursive() const {
  std::vector<PhGraphConnection *> out;
  forEachContainer(_impl->container, [&](PhGraphContainer &c) {
    for (auto *conn : c.getConnections())
      out.push_back(conn);
  });
  return out;
}

std::vector<std::string> PhGraphScene::getNodeTypeNames() const {
  std::vector<std::string> names;
  for (auto *type : PhTypeRegistry::getAllTypes())
    if (isConstructibleGraphNodeType(type))
      names.push_back(type->getName());
  std::ranges::sort(names);
  return names;
}

std::vector<PhVariant> PhGraphScene::getNodeTypeCatalog() const {
  std::vector<PhVariant> catalog;
  for (const auto &typeName : getNodeTypeNames()) {
    auto description = describeNodeType(typeName);
    if (!description.empty())
      catalog.emplace_back(std::make_shared<std::map<std::string, PhVariant>>(
          std::move(description)));
  }
  return catalog;
}

std::map<std::string, PhVariant>
PhGraphScene::describeNodeType(const std::string &typeName) const {
  std::map<std::string, PhVariant> result;
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
  if (!isConstructibleGraphNodeType(type))
    return result;

  result["typeName"] = type->getName();
  result["category"] = nodeTypeCategory(type);
  result["abstract"] = type->isAbstract();
  result["constructible"] = true;
  result["constructorCount"] =
      static_cast<int64_t>(type->getConstructorCount());

  if (auto node = constructGraphNode(typeName)) {
    result["name"] = node->getName();
    result["inputCount"] = static_cast<int64_t>(node->getInputCount());
    result["outputCount"] = static_cast<int64_t>(node->getOutputCount());
    result["portCount"] = static_cast<int64_t>(node->getPortCount());
    result["inputs"] = std::make_shared<std::vector<PhVariant>>(
        portDescriptors(node->getInputs()));
    result["outputs"] = std::make_shared<std::vector<PhVariant>>(
        portDescriptors(node->getOutputs()));
  } else {
    result["name"] = type->getName();
    result["inputCount"] = int64_t(0);
    result["outputCount"] = int64_t(0);
    result["portCount"] = int64_t(0);
    result["inputs"] = std::make_shared<std::vector<PhVariant>>();
    result["outputs"] = std::make_shared<std::vector<PhVariant>>();
  }

  return result;
}

bool PhGraphScene::canConnect(const PhGraphPort *from,
                              const PhGraphPort *to) const {
  return PhGraphContainer::canConnect(from, to);
}

PhGraphConnection *PhGraphScene::connect(PhGraphPort *from, PhGraphPort *to) {
  return _impl->container.connect(from, to);
}

PhGraphConnection *PhGraphScene::connectByPortIds(const std::string &fromPortId,
                                                  const std::string &toPortId) {
  return connect(findPort(fromPortId), findPort(toPortId));
}

PhGraphConnection *PhGraphScene::connectByPortNames(
    PhGraphNode *fromNode, const std::string &fromPortName, PhGraphNode *toNode,
    const std::string &toPortName) {
  if (!fromNode || !toNode)
    return nullptr;
  return connect(fromNode->findOutput(fromPortName),
                 toNode->findInput(toPortName));
}

PhGraphConnection *
PhGraphScene::addConnection(std::shared_ptr<PhGraphConnection> conn) {
  return _impl->container.addConnection(std::move(conn));
}

std::shared_ptr<PhGraphConnection>
PhGraphScene::detachConnection(PhGraphConnection *conn) {
  return _impl->container.detachConnection(conn);
}

void PhGraphScene::removeConnection(PhGraphConnection *conn) {
  _impl->container.removeConnection(conn);
}

std::vector<PhGraphConnection *> PhGraphScene::getConnections() const {
  return _impl->container.getConnections();
}

size_t PhGraphScene::getConnectionCount() const {
  return _impl->container.getConnections().size();
}

PhGraphConnection *PhGraphScene::findConnection(const std::string &id) const {
  for (auto *connection : getAllConnectionsRecursive())
    if (connection && connection->getId() == id)
      return connection;
  return nullptr;
}

std::vector<PhGraphConnection *>
PhGraphScene::connectionsForNode(const PhGraphNode *node) const {
  return _impl->container.connectionsForNode(node);
}

bool PhGraphScene::setPortValueById(const std::string &portId,
                                    PhVariant value) {
  if (auto *port = findPort(portId)) {
    port->setValue(std::move(value));
    return true;
  }
  return false;
}

PhVariant PhGraphScene::getPortValueById(const std::string &portId) const {
  if (auto *port = findPort(portId))
    return port->value();
  return {};
}

bool PhGraphScene::setInputValue(PhGraphNode *node, const std::string &portName,
                                 PhVariant value) {
  if (auto *port = node ? node->findInput(portName) : nullptr) {
    port->setValue(std::move(value));
    return true;
  }
  return false;
}

bool PhGraphScene::setInputValueByNodeId(const std::string &nodeId,
                                         const std::string &portName,
                                         PhVariant value) {
  return setInputValue(findNodeRecursive(nodeId), portName, std::move(value));
}

bool PhGraphScene::setOutputValue(PhGraphNode *node,
                                  const std::string &portName,
                                  PhVariant value) {
  if (auto *port = node ? node->findOutput(portName) : nullptr) {
    port->setValue(std::move(value));
    return true;
  }
  return false;
}

bool PhGraphScene::setOutputValueByNodeId(const std::string &nodeId,
                                          const std::string &portName,
                                          PhVariant value) {
  return setOutputValue(findNodeRecursive(nodeId), portName, std::move(value));
}

PhVariant PhGraphScene::getInputValue(PhGraphNode *node,
                                      const std::string &portName) const {
  if (auto *port = node ? node->findInput(portName) : nullptr)
    return port->value();
  return {};
}

PhVariant
PhGraphScene::getInputValueByNodeId(const std::string &nodeId,
                                    const std::string &portName) const {
  return getInputValue(findNodeRecursive(nodeId), portName);
}

PhVariant PhGraphScene::getOutputValue(PhGraphNode *node,
                                       const std::string &portName) const {
  if (auto *port = node ? node->findOutput(portName) : nullptr)
    return port->value();
  return {};
}

PhVariant
PhGraphScene::getOutputValueByNodeId(const std::string &nodeId,
                                     const std::string &portName) const {
  return getOutputValue(findNodeRecursive(nodeId), portName);
}

void PhGraphScene::rebindConnections() {
  forEachContainer(_impl->container, [&](PhGraphContainer &c) {
    for (auto *node : c.getNodes())
      if (auto *group = dynamic_cast<PhGroupNode *>(node))
        group->rebindInterface();
    for (auto *conn : c.getConnections()) {
      conn->setFromPort(findPort(conn->fromPortId()));
      conn->setToPort(findPort(conn->toPortId()));
    }
    for (auto *node : c.getNodes())
      if (auto *part = dynamic_cast<PhGraphReferenceNode *>(node))
        part->dropAbsentPins();
  });
}

PhGraphExecution PhGraphScene::execution() const { return _impl->execution; }

void PhGraphScene::setExecution(PhGraphExecution execution) {
  if (_impl->execution == execution)
    return;
  _impl->execution = execution;
  if (getSceneState() != SceneState::Stopped)
    for (auto *node : _impl->container.getNodes()) {
      if (_impl->plays(*node) && !node->isStarted())
        node->sceneStart();
      else if (!_impl->plays(*node) && node->isStarted())
        node->sceneStop();
    }
  notifyPropertyChanged("execution");
}

void PhGraphScene::beginRun(std::shared_ptr<PhGraphRun> run) {
  _impl->run = std::move(run);
  _impl->executor.setRun(_impl->run);
}

const std::shared_ptr<PhGraphRun> &PhGraphScene::run() const {
  return _impl->run ? _impl->run : _impl->task.run();
}

const PhGraphRunInfo &PhGraphScene::taskInfo() const {
  return _impl->task.info();
}

bool PhGraphScene::isIdle() const {
  return !hasPulses() &&
         std::ranges::none_of(phNodesSteppedWith(_impl->container),
                              &PhGraphNode::needsGraphTick);
}

bool PhGraphScene::hasPulses() const { return _impl->executor.hasPulses(); }

void PhGraphScene::process() {
  if (_impl->execution != PhGraphExecution::PerEvent || _impl->run) {
    _impl->executor.processAll();
    return;
  }
  // Open, it only listens: a trigger that takes events starts a run for each
  // (PhGraphNode::startRunFor) and fires nothing here.
  for (auto *node : _impl->container.getNodes())
    if (node->isStarted() && node->startsRun() &&
        node->executionPolicy() == PhGraphExecutionPolicy::EveryFrame)
      node->process();
}

void PhGraphScene::refreshParts() {
  if (isStepping()) {
    _impl->partsWaiting = true;
    return;
  }
  _impl->partsWaiting = false;
  // A run goes by what it started with.
  if (_impl->run)
    return;
  const auto refreshIn = [](auto &self, PhGraphContainer &container) -> void {
    for (auto *node : container.getNodes()) {
      if (auto *part = dynamic_cast<PhGraphReferenceNode *>(node);
          part && part->refresh())
        continue;
      if (auto *group = dynamic_cast<PhGroupNode *>(node))
        self(self, group->container());
    }
  };
  refreshIn(refreshIn, _impl->container);
}

void PhGraphScene::forgetPulses(const PhGraphPort *port) {
  if (auto *task = port->getNode()
                       ? PhGraphTaskNode::taskAround(*port->getNode())
                       : nullptr)
    task->executor().forgetPulses(port);
  else
    _impl->executor.forgetPulses(port);
}

bool PhGraphScene::isStepping() const {
  return _impl->ending || _impl->executor.isStepping();
}

void PhGraphScene::routePulses(PhGraphNode &node) {
  // A Task's go on in its next step: it may be anywhere in this one.
  if (auto *task = PhGraphTaskNode::taskAround(node)) {
    if (task->isGoing())
      task->executor().notePulses(node);
    return;
  }
  _impl->executor.routePulses(node);
}

void PhGraphScene::readInputs(PhGraphNode &node) {
  _impl->executor.readInputs(node);
}

double PhGraphScene::startMoment() { return _impl->executor.startMoment(); }

std::string PhGraphScene::startTask(const PhVariant &input) {
  PhGraphInputNode *start = nullptr;
  for (auto *node : _impl->container.getNodes())
    if (!start)
      start = dynamic_cast<PhGraphInputNode *>(node);
  const std::string why = _impl->task.begin(start, input, getName(), nullptr);
  if (why.empty())
    start->startRun(input);
  return why;
}

PhVariant PhGraphScene::taskOutputs() const { return _impl->task.outputs(); }

void PhGraphScene::cancelTask() { _impl->task.stop(PhGraphRunState::Stopped); }

void PhGraphScene::processNode(PhGraphNode *node) {
  if (node && _impl->execution == PhGraphExecution::PerEvent && !_impl->run) {
    if (auto *workflows =
            PhEngine::getInstance().findSubsystem<PhGraphRunServer>();
        workflows && node->startsRun())
      workflows->startGraph(*this, *node);
    return;
  }
  if (!node)
    return;
  if (auto *task = PhGraphTaskNode::taskAround(*node)) {
    if (task->isGoing())
      task->executor().processNode(node);
    return;
  }
  // What is in a For Each has its turn with an item, and none without.
  if (PhGroupNode::apartAround(*node))
    return;
  if (auto *input = dynamic_cast<PhGraphInputNode *>(node);
      input && !_impl->run && input->getParent() == nullptr) {
    if (_impl->execution == PhGraphExecution::Task)
      startTask(phValueFromJson(input->sample()).value_or(PhVariant()));
    else
      input->startRun({}); // nothing else starts one that goes on
    return;
  }
  // To run a node that is a graph with an end is to start it.
  if (auto *part = dynamic_cast<PhGraphReferenceNode *>(node);
      part && part->definition() &&
      part->definition()->execution != PhGraphExecution::Continuous)
    part->pulse("start");
  else if (auto *each = dynamic_cast<PhForEachNode *>(node))
    each->findInput("start")->receivePulse();
  else if (auto *state = dynamic_cast<PhStateNode *>(node))
    state->findInput("start")->receivePulse();
  _impl->executor.processNode(node);
}

int64_t PhGraphScene::processUntilIdle(int64_t maxTicks,
                                       int64_t sleepMilliseconds) {
  if (maxTicks <= 0)
    return 0;

  int64_t ticks = 0;
  for (; ticks < maxTicks; ++ticks) {
    process();

    if (std::ranges::none_of(getAllNodesRecursive(),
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

std::string PhGraphScene::dumpArchive(const std::string &format) const {
  return PhGraphArchive::saveScene(*this).dump(archiveFormatForName(format));
}

bool PhGraphScene::loadArchiveText(const std::string &text,
                                   const std::string &format) {
  bool ok = false;
  PhArchive archive = PhArchive::parse(text, archiveFormatForName(format), &ok);
  return ok && PhGraphArchive::loadScene(*this, archive);
}

bool PhGraphScene::saveToFile(const std::string &path) const {
  return PhGraphArchive::saveToFile(*this, path);
}

PhArchive PhGraphScene::saveArchive() const {
  return PhGraphArchive::saveScene(*this);
}

bool PhGraphScene::loadFromFile(const std::string &path) {
  return PhGraphArchive::loadFromFile(*this, path);
}

std::vector<PhObject *> PhGraphScene::collectObjects() const {
  std::vector<PhObject *> out;
  for (auto *n : getAllNodesRecursive())
    out.push_back(n);
  return out;
}

void PhGraphScene::onSceneLoad() {
  for (auto *n : _impl->container.getNodes())
    n->sceneLoad();
}
void PhGraphScene::onSceneUnload() {
  for (auto *n : _impl->container.getNodes())
    n->sceneUnload();
}
void PhGraphScene::onSceneStart() {
  _impl->executor.startOver();
  _impl->sceneTime = 0.0;
  _impl->frameIndex = 0;
  for (auto *n : _impl->container.getNodes())
    if (_impl->plays(*n))
      n->sceneStart();
}

bool PhGraphScene::isAnyGoing() const {
  return _impl->task.isGoing() ||
         std::ranges::any_of(
             phNodesSteppedWith(_impl->container), [](const auto *node) {
               const auto *part = dynamic_cast<const PhGroupNode *>(node);
               return part && part->isGoing();
             });
}

void PhGraphScene::endGoing() {
  if (_impl->task.isGoing()) {
    _impl->task.stop(PhGraphRunState::Stopped);
    return;
  }
  // What they fire as they end starts nothing new.
  _impl->executor.holdPulses();
  for (auto *node : phNodesSteppedWith(_impl->container))
    if (auto *part = dynamic_cast<PhGroupNode *>(node))
      part->cancel();
}

void PhGraphScene::endTasks() {
  if (!isAnyGoing())
    return;
  _impl->ending = true;
  endGoing();
  // At the pace of a frame: a clean-up watches what it moves.
  auto last = std::chrono::steady_clock::now();
  for (double due = 0.0; isAnyGoing();) {
    onSceneUpdate(due);
    if (!isAnyGoing())
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const auto now = std::chrono::steady_clock::now();
    due = std::chrono::duration<double>(now - last).count();
    last = now;
  }
  _impl->ending = false;
}

void PhGraphScene::onSceneStop() {
  endTasks();
  for (auto *n : _impl->container.getNodes())
    n->sceneStop();
  _impl->executor.reset();
}
void PhGraphScene::onSceneUpdate(double deltaTime) {
  if (!_impl->run)
    if (auto *runs =
            PhEngine::getInstance().findSubsystem<PhGraphRunServer>()) {
      const uint64_t revision = runs->library().revision();
      if (_impl->partsWaiting || revision != _impl->partsRevision)
        refreshParts();
      _impl->partsRevision = revision;
    }
  for (auto *n : _impl->container.getNodes())
    n->sceneUpdate(deltaTime);
  _impl->sceneTime += deltaTime;
  if (_impl->execution == PhGraphExecution::PerEvent && !_impl->run) {
    process();
    return;
  }
  _impl->executor.update(
      PhGraphFrameContext{deltaTime, _impl->sceneTime, _impl->frameIndex++});
  if (_impl->task.settle(deltaTime) &&
      _impl->task.info().state != PhGraphRunState::Failed)
    PH_LOG_INFO("Task {} {} after {:.1f} s", getName(),
                _impl->task.info().state == PhGraphRunState::Succeeded
                    ? "finished"
                    : "was stopped",
                _impl->task.info().duration);
  recordAudioPreviews(deltaTime);
}

const PhGraphAudioPreview *
PhGraphScene::audioPreview(const std::string &portId) const {
  const auto it = _impl->audioPreviews.find(portId);
  return it != _impl->audioPreviews.end() ? &it->second : nullptr;
}

void PhGraphScene::recordAudioPreviews(double deltaTime) {
  // A pin whose value is momentarily empty (a microphone with nothing new
  // this tick) keeps its waveform, and goes on drawing what it was given;
  // only a closed preview loses it.
  std::unordered_set<std::string> open;
  forEachContainer(_impl->container, [&](PhGraphContainer &c) {
    for (auto *node : c.getNodes()) {
      if (!node->previewVisible())
        continue;
      for (auto *port : node->getAllPorts()) {
        if (port->isExec())
          continue;
        auto block = port->value().getAs<PhAudioBuffer>();
        if (block && block->isValid())
          _impl->audioPreviews[port->getId()].append(block);
        else if (!_impl->audioPreviews.contains(port->getId()))
          continue;
        open.insert(port->getId());
      }
    }
  });
  std::erase_if(_impl->audioPreviews,
                [&](const auto &entry) { return !open.contains(entry.first); });
  for (auto &[portId, wave] : _impl->audioPreviews)
    wave.advance(deltaTime);
}

bool PhGraphScene::startAs(const std::string &starter) {
  if (starter == "Task") {
    setExecution(PhGraphExecution::Task);
    auto *from = addNode(std::make_shared<PhGraphInputNode>());
    // Stands in for the work, until there is some.
    auto *work = addNode(std::make_shared<PhTweenNode>());
    work->setPosition({320.0f, 0.0f});
    auto output = std::make_shared<PhGraphOutputNode>();
    output->setOutputs({"progress (number): 0 to 1"});
    output->setPosition({640.0f, 0.0f});
    auto *to = addNode(std::move(output));
    connect(from->findOutput("started"), work->findInput("in"));
    connect(work->findOutput("done"), to->findInput("finish"));
    connect(work->findOutput("progress"), to->findInput("progress"));
    return true;
  }
  if (starter != "Workflow")
    return false;
  setExecution(PhGraphExecution::PerEvent);
  auto input = std::make_shared<PhGraphInputNode>();
  input->setInputs({"text (text)"});
  input->setSample(R"({"text": "hello"})");
  auto output = std::make_shared<PhGraphOutputNode>();
  output->setPosition({420.0f, 0.0f});
  auto *from = addNode(std::move(input));
  auto *to = addNode(std::move(output));
  connect(from->findOutput("started"), to->findInput("finish"));
  connect(from->findOutput("text"), to->findInput("result"));
  return true;
}

PH_REGISTRATION {
  PhEnum<PhGraphExecution>("GraphExecution")
      .module("SceneGraph")
      .value("Continuous", PhGraphExecution::Continuous)
      .value("Task", PhGraphExecution::Task)
      .value("PerEvent", PhGraphExecution::PerEvent);

  PhType<PhGraphScene>("GraphScene")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhScene>()
      .type_meta(PhMeta::Description,
                 "Nodes wired into logic that runs while the project plays.")
      .type_meta(PhMeta::SceneKind, "Graph")
      .type_meta(PhMeta::Starters,
                 "Task\tStarted, runs to its end, and can be cancelled: grasp, "
                 "drive to the dock.\n"
                 "Workflow\tRuns once for each event, from its input to its "
                 "output.")
      .type_meta(PhMeta::AssetIcon, "binary-tree")
      .type_meta(PhMeta::AssetColor, "#c586c0")
      .property("execution", &PhGraphScene::execution,
                &PhGraphScene::setExecution)
      .meta(
          PhMeta::Description,
          "Continuous steps the graph every frame, with the latest values: "
          "sensors, pictures, sound, robots. Task is started by the graph "
          "it is a node of, steps every frame until it is over, and can be "
          "cancelled: grasp, drive to the dock. PerEvent makes it a workflow: "
          "each event (a call, a press of a trigger) runs a copy of the "
          "graph of its own to its end, many at once.")
      .readonly_property("nodes", &PhGraphScene::getNodes)
      .readonly_property("nodeCount",
                         [](const PhGraphScene &s) {
                           return static_cast<int64_t>(s.getNodeCount());
                         })
      .readonly_property("allNodes", &PhGraphScene::getAllNodesRecursive)
      .readonly_property("connections", &PhGraphScene::getConnections)
      .readonly_property("connectionCount",
                         [](const PhGraphScene &s) {
                           return static_cast<int64_t>(s.getConnectionCount());
                         })
      .readonly_property("allConnections",
                         &PhGraphScene::getAllConnectionsRecursive)
      .readonly_property("nodeTypeNames", &PhGraphScene::getNodeTypeNames)
      .readonly_property("nodeTypeCatalog", &PhGraphScene::getNodeTypeCatalog)
      .method("getNodeTypeNames", &PhGraphScene::getNodeTypeNames)
      .method("getNodeTypeCatalog", &PhGraphScene::getNodeTypeCatalog)
      .method("describeNodeType", &PhGraphScene::describeNodeType)
      .params({"typeName"})
      .method("createNode", &PhGraphScene::createNode)
      .method("createNodeInGroup", &PhGraphScene::createNodeInGroup)
      .method("findNode", &PhGraphScene::findNode)
      .method("findNodeRecursive", &PhGraphScene::findNodeRecursive)
      .method("findPort", &PhGraphScene::findPort)
      .method("connect", &PhGraphScene::connect)
      .method("connectByPortIds", &PhGraphScene::connectByPortIds)
      .method("connectByPortNames", &PhGraphScene::connectByPortNames)
      .method("findConnection", &PhGraphScene::findConnection)
      .method("connectionsForNode", &PhGraphScene::connectionsForNode)
      .method("setPortValueById", &PhGraphScene::setPortValueById)
      .params({"portId", "value"})
      .method("getPortValueById", &PhGraphScene::getPortValueById)
      .params({"portId"})
      .method("setInputValue", &PhGraphScene::setInputValue)
      .params({"node", "portName", "value"})
      .method("setInputValueByNodeId", &PhGraphScene::setInputValueByNodeId)
      .params({"nodeId", "portName", "value"})
      .method("setOutputValue", &PhGraphScene::setOutputValue)
      .params({"node", "portName", "value"})
      .method("setOutputValueByNodeId", &PhGraphScene::setOutputValueByNodeId)
      .params({"nodeId", "portName", "value"})
      .method("getInputValue", &PhGraphScene::getInputValue)
      .params({"node", "portName"})
      .method("getInputValueByNodeId", &PhGraphScene::getInputValueByNodeId)
      .params({"nodeId", "portName"})
      .method("getOutputValue", &PhGraphScene::getOutputValue)
      .params({"node", "portName"})
      .method("getOutputValueByNodeId", &PhGraphScene::getOutputValueByNodeId)
      .params({"nodeId", "portName"})
      .method("process", &PhGraphScene::process)
      .method("processNode", &PhGraphScene::processNode)
      .params({"node"})
      .method("processUntilIdle", &PhGraphScene::processUntilIdle)
      .params({"maxTicks", "sleepMilliseconds"})
      .defaults({int64_t(64), int64_t(1)})
      .method("dumpArchive", &PhGraphScene::dumpArchive)
      .params({"format"})
      .defaults({"yaml"})
      .method("loadArchiveText", &PhGraphScene::loadArchiveText)
      .params({"text", "format"})
      .defaults({"yaml"});
}
