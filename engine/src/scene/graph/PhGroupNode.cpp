#include "scene/graph/PhGroupNode.hpp"

#include "math/PhRandom.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphInterfaceNode.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <algorithm>

struct PhGroupNode::Impl {
  PhGraphContainer container;
  std::vector<PhGraphInterfaceSlot> slots;
  PhGraphInterfaceNode *inputAnchor = nullptr;
  PhGraphInterfaceNode *outputAnchor = nullptr;
};

PhGroupNode::PhGroupNode() : PhGroupNode("Group") {}

PhGroupNode::PhGroupNode(const std::string &name)
    : PhGraphNode(name), _impl(std::make_unique<Impl>()) {
  ensureAnchors();
}

PhGroupNode::~PhGroupNode() = default;

PhGraphContainer &PhGroupNode::container() { return _impl->container; }
const PhGraphContainer &PhGroupNode::container() const {
  return _impl->container;
}

void PhGroupNode::setGraph(PhGraphScene *graph) {
  PhGraphNode::setGraph(graph);
  for (auto *child : _impl->container.getNodes())
    child->setGraph(graph);
}

PhGraphNode *PhGroupNode::addNode(std::shared_ptr<PhGraphNode> node) {
  if (!node)
    return nullptr;
  auto *raw = node.get();
  raw->setGraph(getGraph());
  raw->setParent(this);
  if (isLoaded())
    raw->sceneLoad();
  if (isStarted())
    raw->sceneStart();
  _impl->container.addNode(std::move(node));
  return raw;
}

std::shared_ptr<PhGraphNode> PhGroupNode::detachNode(PhGraphNode *node) {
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

void PhGroupNode::removeNode(PhGraphNode *node) {
  _impl->container.removeConnectionsForNode(node);
  detachNode(node);
}

PhGraphInterfaceNode *PhGroupNode::inputAnchor() const {
  return _impl->inputAnchor;
}
PhGraphInterfaceNode *PhGroupNode::outputAnchor() const {
  return _impl->outputAnchor;
}

const std::vector<PhGraphInterfaceSlot> &PhGroupNode::interfaceSlots() const {
  return _impl->slots;
}

PhGraphInterfaceNode *
PhGroupNode::anchorFor(PhGraphPortDirection direction) const {
  return direction == PhGraphPortDirection::Input ? _impl->inputAnchor
                                                  : _impl->outputAnchor;
}

std::string PhGroupNode::addSlot(PhGraphPortDirection direction,
                                 const std::string &name, std::string dataType,
                                 PhGraphPortKind kind) {
  ensureAnchors();

  PhGraphPort *externalPort = nullptr;
  PhGraphPort *proxyPort = nullptr;
  if (direction == PhGraphPortDirection::Input) {
    // Group input: an input on the group node, mirrored as an output pin on
    // the input anchor (interior nodes read from it).
    externalPort = addInput(name, dataType, kind);
    proxyPort = _impl->inputAnchor->addOutput(name, dataType, kind);
  } else {
    // Group output: an output on the group node, mirrored as an input pin on
    // the output anchor (interior nodes write to it).
    externalPort = addOutput(name, dataType, kind);
    proxyPort = _impl->outputAnchor->addInput(name, dataType, kind);
  }

  PhGraphInterfaceSlot slot;
  slot.id = PhRandom::randId();
  slot.name = name;
  slot.dataType = std::move(dataType);
  slot.kind = kind;
  slot.direction = direction;
  slot.externalPortId = externalPort ? externalPort->getId() : std::string{};
  slot.proxyPortId = proxyPort ? proxyPort->getId() : std::string{};
  _impl->slots.push_back(slot);
  notifyPropertyChanged("interface");
  return slot.id;
}

void PhGroupNode::removeSlot(const std::string &slotId) {
  auto it = std::find_if(_impl->slots.begin(), _impl->slots.end(),
                         [&](const auto &s) { return s.id == slotId; });
  if (it == _impl->slots.end())
    return;

  auto dropConnections = [](PhGraphContainer *c, const std::string &portId) {
    if (!c)
      return;
    for (auto *conn : c->getConnections())
      if (conn->fromPortId() == portId || conn->toPortId() == portId)
        c->removeConnection(conn);
  };

  // External face lives in the container that owns this group node.
  PhGraphContainer *enclosing =
      getParent() ? &getParent()->container()
                  : (getGraph() ? &getGraph()->rootContainer() : nullptr);
  dropConnections(enclosing, it->externalPortId);
  if (auto *ext = findPort(it->externalPortId))
    removePort(ext);

  // Interior face lives on the anchor inside this group's container.
  if (PhGraphInterfaceNode *anchor = anchorFor(it->direction)) {
    dropConnections(&_impl->container, it->proxyPortId);
    if (auto *proxy = anchor->findPort(it->proxyPortId))
      anchor->removePort(proxy);
  }

  _impl->slots.erase(it);
  notifyPropertyChanged("interface");
}

void PhGroupNode::renameSlot(const std::string &slotId,
                             const std::string &name) {
  auto it = std::find_if(_impl->slots.begin(), _impl->slots.end(),
                         [&](const auto &s) { return s.id == slotId; });
  if (it == _impl->slots.end())
    return;
  it->name = name;
  if (auto *ext = findPort(it->externalPortId))
    ext->setName(name);
  if (PhGraphInterfaceNode *anchor = anchorFor(it->direction))
    if (auto *proxy = anchor->findPort(it->proxyPortId))
      proxy->setName(name);
  notifyPropertyChanged("interface");
}

void PhGroupNode::retypeSlot(const std::string &slotId,
                             const std::string &dataType) {
  auto it = std::find_if(_impl->slots.begin(), _impl->slots.end(),
                         [&](const auto &s) { return s.id == slotId; });
  if (it == _impl->slots.end())
    return;
  it->dataType = dataType;
  if (auto *ext = findPort(it->externalPortId))
    ext->setDataType(dataType);
  if (PhGraphInterfaceNode *anchor = anchorFor(it->direction))
    if (auto *proxy = anchor->findPort(it->proxyPortId))
      proxy->setDataType(dataType);
  notifyPropertyChanged("interface");
}

void PhGroupNode::setSlotKind(const std::string &slotId, PhGraphPortKind kind) {
  auto it = std::find_if(_impl->slots.begin(), _impl->slots.end(),
                         [&](const auto &s) { return s.id == slotId; });
  if (it == _impl->slots.end())
    return;
  it->kind = kind;
  if (auto *ext = findPort(it->externalPortId))
    ext->setKind(kind);
  if (PhGraphInterfaceNode *anchor = anchorFor(it->direction))
    if (auto *proxy = anchor->findPort(it->proxyPortId))
      proxy->setKind(kind);
  notifyPropertyChanged("interface");
}

const PhGraphInterfaceSlot *
PhGroupNode::findSlot(const std::string &slotId) const {
  for (const auto &s : _impl->slots)
    if (s.id == slotId)
      return &s;
  return nullptr;
}

const PhGraphInterfaceSlot *
PhGroupNode::slotForPort(const std::string &portId) const {
  for (const auto &s : _impl->slots)
    if (s.externalPortId == portId || s.proxyPortId == portId)
      return &s;
  return nullptr;
}

void PhGroupNode::restoreSlot(const PhGraphInterfaceSlot &slot) {
  _impl->slots.push_back(slot);
  notifyPropertyChanged("interface");
}

void PhGroupNode::eraseSlotRecord(const std::string &slotId) {
  auto it = std::find_if(_impl->slots.begin(), _impl->slots.end(),
                         [&](const auto &s) { return s.id == slotId; });
  if (it == _impl->slots.end())
    return;
  _impl->slots.erase(it);
  notifyPropertyChanged("interface");
}

void PhGroupNode::clearContents() {
  for (auto *child : _impl->container.getNodes())
    detachNode(child);
  _impl->inputAnchor = nullptr;
  _impl->outputAnchor = nullptr;
}

void PhGroupNode::rebindInterface() {
  // Anchors are serialized as ordinary interface nodes in the container; find
  // them again after a load so slot faces resolve to live ports.
  _impl->inputAnchor = nullptr;
  _impl->outputAnchor = nullptr;
  for (auto *node : _impl->container.getNodes()) {
    if (auto *anchor = dynamic_cast<PhGraphInterfaceNode *>(node)) {
      if (anchor->isOutputSide())
        _impl->outputAnchor = anchor;
      else
        _impl->inputAnchor = anchor;
    }
  }
  ensureAnchors();
}

void PhGroupNode::ensureAnchors() {
  if (!_impl->inputAnchor) {
    auto anchor = std::make_shared<PhGraphInterfaceNode>(false);
    anchor->setPosition({-280.0f, 0.0f});
    _impl->inputAnchor = anchor.get();
    addNode(std::move(anchor));
  }
  if (!_impl->outputAnchor) {
    auto anchor = std::make_shared<PhGraphInterfaceNode>(true);
    anchor->setPosition({280.0f, 0.0f});
    _impl->outputAnchor = anchor.get();
    addNode(std::move(anchor));
  }
}

void PhGroupNode::sceneLoad() {
  PhGraphNode::sceneLoad();
  for (auto *child : _impl->container.getNodes())
    child->sceneLoad();
}
void PhGroupNode::sceneUnload() {
  for (auto *child : _impl->container.getNodes())
    child->sceneUnload();
  PhGraphNode::sceneUnload();
}
void PhGroupNode::sceneStart() {
  PhGraphNode::sceneStart();
  for (auto *child : _impl->container.getNodes())
    child->sceneStart();
}
void PhGroupNode::sceneStop() {
  for (auto *child : _impl->container.getNodes())
    child->sceneStop();
  PhGraphNode::sceneStop();
}
void PhGroupNode::sceneUpdate(double deltaTime) {
  PhGraphNode::sceneUpdate(deltaTime);
  for (auto *child : _impl->container.getNodes())
    child->sceneUpdate(deltaTime);
}

void PhGroupNode::process() {}

PH_REGISTRATION {
  PhType<PhGroupNode>("GroupNode")
      .module("SceneGraph")
      .constructor<>()
      .constructor<const std::string &>()
      .base_class<PhGraphNode>();
}
