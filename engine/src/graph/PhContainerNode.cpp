#include "graph/PhContainerNode.hpp"

#include "graph/PhGraph.hpp"
#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphInterfaceNode.hpp"
#include "math/PhRandom.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>

struct PhContainerNode::Impl {
  PhGraphContainer container;
  std::vector<PhGraphInterfaceSlot> slots;
  PhGraphInterfaceNode *inputAnchor = nullptr;
  PhGraphInterfaceNode *outputAnchor = nullptr;
  bool hasFaces = true;
};

PhContainerNode::PhContainerNode(const std::string &name, bool hasFaces)
    : PhGraphNode(name), _impl(std::make_unique<Impl>()) {
  _impl->hasFaces = hasFaces;
  ensureAnchors();
}

PhContainerNode::~PhContainerNode() = default;

PhGraphContainer &PhContainerNode::container() { return _impl->container; }
const PhGraphContainer &PhContainerNode::container() const {
  return _impl->container;
}

void PhContainerNode::setGraph(PhGraph *graph) {
  PhGraphNode::setGraph(graph);
  for (auto *child : _impl->container.nodes())
    child->setGraph(graph);
}

PhGraphNode *PhContainerNode::addNode(std::shared_ptr<PhGraphNode> node) {
  if (!node)
    return nullptr;
  auto *raw = node.get();
  // Its parents first: a node that is another graph looks up through them for
  // itself (PhGraphPartNode).
  raw->setParent(this);
  raw->setGraph(graph());
  syncDriven(*raw);
  _impl->container.addNode(std::move(node));
  return raw;
}

namespace {

void end(PhGraphNode &node) {
  if (node.isStarted())
    node.stopNode();
  if (node.isLoaded())
    node.unloadNode();
  node.setGraph(nullptr);
  node.setParent(nullptr);
}

} // namespace

std::shared_ptr<PhGraphNode> PhContainerNode::detachNode(PhGraphNode *node) {
  std::shared_ptr<PhGraphNode> owned = _impl->container.detachNode(node);
  if (owned)
    end(*owned);
  return owned;
}

std::vector<std::shared_ptr<PhGraphNode>> PhContainerNode::takeContents() {
  std::vector<std::shared_ptr<PhGraphNode>> taken;
  for (auto *node : _impl->container.nodes()) {
    _impl->container.removeConnectionsForNode(node);
    taken.push_back(_impl->container.detachNode(node));
  }
  _impl->inputAnchor = nullptr;
  _impl->outputAnchor = nullptr;
  return taken;
}

void PhContainerNode::letGo(
    std::vector<std::shared_ptr<PhGraphNode>> contents) {
  for (const auto &node : contents)
    end(*node);
}

void PhContainerNode::removeNode(PhGraphNode *node) {
  _impl->container.removeConnectionsForNode(node);
  detachNode(node);
}

PhGraphInterfaceNode *PhContainerNode::inputAnchor() const {
  return _impl->inputAnchor;
}
PhGraphInterfaceNode *PhContainerNode::outputAnchor() const {
  return _impl->outputAnchor;
}

const std::vector<PhGraphInterfaceSlot> &
PhContainerNode::interfaceSlots() const {
  return _impl->slots;
}

PhGraphInterfaceNode *
PhContainerNode::anchorFor(PhGraphPortDirection direction) const {
  return direction == PhGraphPortDirection::Input ? _impl->inputAnchor
                                                  : _impl->outputAnchor;
}

std::string PhContainerNode::addSlot(PhGraphPortDirection direction,
                                     const std::string &name,
                                     std::string dataType,
                                     PhGraphPortKind kind) {
  if (!_impl->hasFaces)
    return {};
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
  slot.externalPortId = externalPort ? externalPort->id() : std::string{};
  slot.proxyPortId = proxyPort ? proxyPort->id() : std::string{};
  _impl->slots.push_back(slot);
  notifyPropertyChanged("interface");
  return slot.id;
}

void PhContainerNode::removeSlot(const std::string &slotId) {
  auto it = std::find_if(_impl->slots.begin(), _impl->slots.end(),
                         [&](const auto &s) { return s.id == slotId; });
  if (it == _impl->slots.end())
    return;

  auto dropConnections = [](PhGraphContainer *c, const std::string &portId) {
    if (!c)
      return;
    for (auto *conn : c->connections())
      if (conn->fromPortId() == portId || conn->toPortId() == portId)
        c->removeConnection(conn);
  };

  // External face lives in the container that owns this group node.
  PhGraphContainer *enclosing =
      parent() ? &parent()->container()
               : (graph() ? &graph()->rootContainer() : nullptr);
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

void PhContainerNode::renameSlot(const std::string &slotId,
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

void PhContainerNode::retypeSlot(const std::string &slotId,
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

void PhContainerNode::setSlotKind(const std::string &slotId,
                                  PhGraphPortKind kind) {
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

PhGraphPort *
PhContainerNode::proxyPort(const PhGraphInterfaceSlot &slot) const {
  if (const PhGraphInterfaceNode *anchor = anchorFor(slot.direction))
    if (auto *port = anchor->findPort(slot.proxyPortId))
      return port;
  return _impl->container.findPortLocal(slot.proxyPortId);
}

void PhContainerNode::clearSlots() { _impl->slots.clear(); }

const PhGraphInterfaceSlot *
PhContainerNode::findSlot(const std::string &slotId) const {
  for (const auto &s : _impl->slots)
    if (s.id == slotId)
      return &s;
  return nullptr;
}

const PhGraphInterfaceSlot *
PhContainerNode::slotForPort(const std::string &portId) const {
  for (const auto &s : _impl->slots)
    if (s.externalPortId == portId || s.proxyPortId == portId)
      return &s;
  return nullptr;
}

void PhContainerNode::restoreSlot(const PhGraphInterfaceSlot &slot) {
  _impl->slots.push_back(slot);
  notifyPropertyChanged("interface");
}

void PhContainerNode::eraseSlotRecord(const std::string &slotId) {
  auto it = std::find_if(_impl->slots.begin(), _impl->slots.end(),
                         [&](const auto &s) { return s.id == slotId; });
  if (it == _impl->slots.end())
    return;
  _impl->slots.erase(it);
  notifyPropertyChanged("interface");
}

void PhContainerNode::clearContents() {
  for (auto *child : _impl->container.nodes())
    removeNode(child);
  _impl->inputAnchor = nullptr;
  _impl->outputAnchor = nullptr;
}

void PhContainerNode::rebindInterface() {
  if (!ownsContents())
    return;
  // Anchors are serialized as ordinary interface nodes in the container; find
  // them again after a load so slot faces resolve to live ports.
  _impl->inputAnchor = nullptr;
  _impl->outputAnchor = nullptr;
  for (auto *node : _impl->container.nodes()) {
    if (auto *anchor = dynamic_cast<PhGraphInterfaceNode *>(node)) {
      if (anchor->isOutputSide())
        _impl->outputAnchor = anchor;
      else
        _impl->inputAnchor = anchor;
    }
  }
  ensureAnchors();
}

void PhContainerNode::ensureAnchors() {
  if (!_impl->hasFaces)
    return;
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

size_t PhContainerNode::drivenCount() const {
  return _impl->container.nodeCount();
}
PhNode *PhContainerNode::drivenAt(size_t index) const {
  return _impl->container.nodeAt(index);
}

PhContainerNode *PhContainerNode::apartAround(const PhGraphNode &node) {
  for (PhContainerNode *group = node.parent(); group; group = group->parent())
    if (group->runsApart())
      return group;
  return nullptr;
}

void PhContainerNode::process() {}

PH_REGISTRATION {
  PhType<PhContainerNode>("ContainerNode").module("Graph").base<PhGraphNode>();
}
