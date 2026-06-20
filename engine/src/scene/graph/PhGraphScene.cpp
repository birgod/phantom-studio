#include "PhGraphScene.hpp"
#include "PhGraphConnection.hpp"
#include "PhGraphNode.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

struct PhGraphScene::Impl {
  std::vector<std::shared_ptr<PhGraphNode>> nodes;
  std::vector<std::shared_ptr<PhGraphConnection>> connections;
};

PhGraphScene::PhGraphScene()
    : PhScene(SceneType::SceneGraph), _impl(std::make_unique<Impl>()) {}

PhGraphScene::~PhGraphScene() {
  if (getSceneState() != SceneState::Stopped)
    stop();
  if (isLoaded())
    unload();
}

PhGraphNode *PhGraphScene::addNode(std::shared_ptr<PhGraphNode> node) {
  if (!node)
    return nullptr;
  auto *raw = node.get();
  raw->setGraph(this);
  if (isLoaded())
    raw->load();
  if (getSceneState() != SceneState::Stopped)
    raw->start();
  _impl->nodes.push_back(std::move(node));
  return raw;
}

std::shared_ptr<PhGraphNode> PhGraphScene::detachNode(PhGraphNode *node) {
  auto it = std::find_if(_impl->nodes.begin(), _impl->nodes.end(),
                         [node](const auto &n) { return n.get() == node; });
  if (it == _impl->nodes.end())
    return nullptr;
  std::shared_ptr<PhGraphNode> owned = std::move(*it);
  _impl->nodes.erase(it);
  if (owned->isStarted())
    owned->stop();
  if (owned->isLoaded())
    owned->unload();
  owned->setGraph(nullptr);
  return owned;
}

void PhGraphScene::removeNode(PhGraphNode *node) {
  for (auto *conn : connectionsForNode(node))
    removeConnection(conn);
  detachNode(node); // dropped here -> deleted
}

std::vector<PhGraphNode *> PhGraphScene::getNodes() const {
  std::vector<PhGraphNode *> result;
  result.reserve(_impl->nodes.size());
  for (const auto &n : _impl->nodes)
    result.push_back(n.get());
  return result;
}

size_t PhGraphScene::getNodeCount() const { return _impl->nodes.size(); }

PhGraphNode *PhGraphScene::findNode(const std::string &id) const {
  for (const auto &n : _impl->nodes)
    if (n->getId() == id)
      return n.get();
  return nullptr;
}

PhGraphPort *PhGraphScene::findPort(const std::string &portId) const {
  for (const auto &n : _impl->nodes)
    if (auto *p = n->findPort(portId))
      return p;
  return nullptr;
}

bool PhGraphScene::canConnect(const PhGraphPort *from,
                              const PhGraphPort *to) const {
  if (!from || !to || from == to)
    return false;
  if (!from->isOutput() || !to->isInput())
    return false;
  if (from->getNode() == to->getNode())
    return false;
  if (from->dataType() != "any" && to->dataType() != "any" &&
      from->dataType() != to->dataType())
    return false;
  return true;
}

PhGraphConnection *PhGraphScene::connect(PhGraphPort *from, PhGraphPort *to) {
  // Normalize so callers may pass the endpoints in either order.
  if (from && to && from->isInput() && to->isOutput())
    std::swap(from, to);
  if (!canConnect(from, to))
    return nullptr;
  return addConnection(std::make_shared<PhGraphConnection>(from, to));
}

PhGraphConnection *
PhGraphScene::addConnection(std::shared_ptr<PhGraphConnection> conn) {
  if (!conn)
    return nullptr;
  auto *raw = conn.get();
  _impl->connections.push_back(std::move(conn));
  return raw;
}

std::shared_ptr<PhGraphConnection>
PhGraphScene::detachConnection(PhGraphConnection *conn) {
  auto it = std::find_if(_impl->connections.begin(), _impl->connections.end(),
                         [conn](const auto &c) { return c.get() == conn; });
  if (it == _impl->connections.end())
    return nullptr;
  std::shared_ptr<PhGraphConnection> owned = std::move(*it);
  _impl->connections.erase(it);
  return owned;
}

void PhGraphScene::removeConnection(PhGraphConnection *conn) {
  detachConnection(conn);
}

std::vector<PhGraphConnection *> PhGraphScene::getConnections() const {
  std::vector<PhGraphConnection *> result;
  result.reserve(_impl->connections.size());
  for (const auto &c : _impl->connections)
    result.push_back(c.get());
  return result;
}

std::vector<PhGraphConnection *>
PhGraphScene::connectionsForNode(const PhGraphNode *node) const {
  std::vector<PhGraphConnection *> result;
  if (!node)
    return result;
  for (const auto &c : _impl->connections) {
    auto *from = c->fromPort();
    auto *to = c->toPort();
    if ((from && from->getNode() == node) || (to && to->getNode() == node))
      result.push_back(c.get());
  }
  return result;
}

void PhGraphScene::rebindConnections() {
  for (const auto &c : _impl->connections) {
    c->setFromPort(findPort(c->fromPortId()));
    c->setToPort(findPort(c->toPortId()));
  }
}

void PhGraphScene::process() {
  // Kahn topological sort over node-level dependencies derived from
  // output->input connections. Cyclic remainders are skipped.
  std::unordered_map<PhGraphNode *, int> indegree;
  std::unordered_map<PhGraphNode *, std::vector<PhGraphNode *>> downstream;
  // Each input port is fed by the output port of the connection targeting it.
  std::unordered_map<PhGraphPort *, PhGraphPort *> feeders;
  for (const auto &n : _impl->nodes)
    indegree[n.get()] = 0;

  for (const auto &c : _impl->connections) {
    auto *from = c->fromPort();
    auto *to = c->toPort();
    if (!from || !to)
      continue;
    feeders[to] = from;
    auto *src = from->getNode();
    auto *dst = to->getNode();
    if (!src || !dst || src == dst)
      continue;
    downstream[src].push_back(dst);
    ++indegree[dst];
  }

  std::vector<PhGraphNode *> ready;
  for (auto &[node, deg] : indegree)
    if (deg == 0)
      ready.push_back(node);

  std::unordered_set<PhGraphNode *> processed;
  while (!ready.empty()) {
    auto *node = ready.back();
    ready.pop_back();
    if (!processed.insert(node).second)
      continue;
    // Pull upstream outputs into this node's inputs before evaluating.
    for (auto *in : node->getInputs())
      if (auto it = feeders.find(in); it != feeders.end() && it->second)
        in->setValue(it->second->value());
    node->process();
    for (auto *next : downstream[node])
      if (--indegree[next] == 0)
        ready.push_back(next);
  }
}

std::vector<PhObject *> PhGraphScene::collectObjects() const {
  std::vector<PhObject *> out;
  out.reserve(_impl->nodes.size());
  for (const auto &n : _impl->nodes)
    out.push_back(n.get());
  return out;
}

void PhGraphScene::onSceneLoad() {
  for (const auto &n : _impl->nodes)
    n->load();
}
void PhGraphScene::onSceneUnload() {
  for (const auto &n : _impl->nodes)
    n->unload();
}
void PhGraphScene::onSceneStart() {
  for (const auto &n : _impl->nodes)
    n->start();
}
void PhGraphScene::onSceneStop() {
  for (const auto &n : _impl->nodes)
    n->stop();
}
void PhGraphScene::onSceneUpdate(double deltaTime) {
  for (const auto &n : _impl->nodes)
    n->update(deltaTime);
  // While the scene is running, the loop drives dataflow evaluation each update
  // (PhScene::update only reaches here in the Running state). Editing happens
  // in the Stopped state, where process() is instead invoked explicitly.
  process();
}

PH_REGISTRATION {
  PhType<PhGraphScene>("PhGraphScene").constructor<>().base_class<PhScene>();
}
