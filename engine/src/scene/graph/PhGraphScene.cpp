#include "PhGraphScene.hpp"
#include "PhGraphConnection.hpp"
#include "PhGraphContainer.hpp"
#include "PhGraphExecutor.hpp"
#include "PhGraphNode.hpp"
#include "PhGraphPort.hpp"
#include "PhGroupNode.hpp"
#include "PhReflection.hpp"
#include <functional>

namespace {

// Depth-first walk over a container and every nested group container.
void forEachContainer(PhGraphContainer &container,
                      const std::function<void(PhGraphContainer &)> &fn) {
  fn(container);
  for (auto *node : container.getNodes())
    if (auto *group = dynamic_cast<PhGroupNode *>(node))
      forEachContainer(group->container(), fn);
}

} // namespace

struct PhGraphScene::Impl {
  PhGraphContainer container;
  PhGraphExecutor executor;
  double sceneTime = 0.0;
  uint64_t frameIndex = 0;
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
    raw->load();
  if (getSceneState() != SceneState::Stopped)
    raw->start();
  _impl->container.addNode(std::move(node));
  return raw;
}

std::shared_ptr<PhGraphNode> PhGraphScene::detachNode(PhGraphNode *node) {
  std::shared_ptr<PhGraphNode> owned = _impl->container.detachNode(node);
  if (!owned)
    return nullptr;
  if (owned->isStarted())
    owned->stop();
  if (owned->isLoaded())
    owned->unload();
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

bool PhGraphScene::canConnect(const PhGraphPort *from,
                              const PhGraphPort *to) const {
  return PhGraphContainer::canConnect(from, to);
}

PhGraphConnection *PhGraphScene::connect(PhGraphPort *from, PhGraphPort *to) {
  return _impl->container.connect(from, to);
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

std::vector<PhGraphConnection *>
PhGraphScene::connectionsForNode(const PhGraphNode *node) const {
  return _impl->container.connectionsForNode(node);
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
  });
}

void PhGraphScene::process() { _impl->executor.processAll(*this); }

void PhGraphScene::processNode(PhGraphNode *node) {
  _impl->executor.processNode(*this, node);
}

std::vector<PhObject *> PhGraphScene::collectObjects() const {
  std::vector<PhObject *> out;
  for (auto *n : getAllNodesRecursive())
    out.push_back(n);
  return out;
}

void PhGraphScene::onSceneLoad() {
  for (auto *n : _impl->container.getNodes())
    n->load();
}
void PhGraphScene::onSceneUnload() {
  for (auto *n : _impl->container.getNodes())
    n->unload();
}
void PhGraphScene::onSceneStart() {
  _impl->executor.reset();
  _impl->sceneTime = 0.0;
  _impl->frameIndex = 0;
  for (auto *n : _impl->container.getNodes())
    n->start();
}
void PhGraphScene::onSceneStop() {
  for (auto *n : _impl->container.getNodes())
    n->stop();
  _impl->executor.reset();
}
void PhGraphScene::onSceneUpdate(double deltaTime) {
  for (auto *n : _impl->container.getNodes())
    n->update(deltaTime);
  _impl->sceneTime += deltaTime;
  _impl->executor.update(*this, PhGraphFrameContext{deltaTime, _impl->sceneTime,
                                                    _impl->frameIndex++});
}

PH_REGISTRATION {
  PhType<PhGraphScene>("PhGraphScene").constructor<>().base_class<PhScene>();
}
