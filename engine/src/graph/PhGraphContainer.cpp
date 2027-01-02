#include "graph/PhGraphContainer.hpp"

#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhGraphPort.hpp"

#include <algorithm>

PhGraphContainer::PhGraphContainer() = default;
PhGraphContainer::~PhGraphContainer() = default;

PhGraphNode *PhGraphContainer::addNode(std::shared_ptr<PhGraphNode> node) {
  if (!node)
    return nullptr;
  auto *raw = node.get();
  _nodes.push_back(std::move(node));
  return raw;
}

std::shared_ptr<PhGraphNode> PhGraphContainer::detachNode(PhGraphNode *node) {
  auto it = std::find_if(_nodes.begin(), _nodes.end(),
                         [node](const auto &n) { return n.get() == node; });
  if (it == _nodes.end())
    return nullptr;
  std::shared_ptr<PhGraphNode> owned = std::move(*it);
  _nodes.erase(it);
  return owned;
}

void PhGraphContainer::moveNode(const PhGraphNode *node, size_t index) {
  auto it = std::find_if(_nodes.begin(), _nodes.end(),
                         [node](const auto &n) { return n.get() == node; });
  if (it == _nodes.end())
    return;
  std::shared_ptr<PhGraphNode> moved = std::move(*it);
  _nodes.erase(it);
  index = std::min(index, _nodes.size());
  _nodes.insert(_nodes.begin() + static_cast<std::ptrdiff_t>(index),
                std::move(moved));
}

std::vector<PhGraphNode *> PhGraphContainer::nodes() const {
  std::vector<PhGraphNode *> result;
  result.reserve(_nodes.size());
  for (const auto &n : _nodes)
    result.push_back(n.get());
  return result;
}

std::shared_ptr<PhGraphNode>
PhGraphContainer::nodeShared(const PhGraphNode *node) const {
  for (const auto &n : _nodes)
    if (n.get() == node)
      return n;
  return nullptr;
}

size_t PhGraphContainer::nodeCount() const { return _nodes.size(); }

PhGraphNode *PhGraphContainer::nodeAt(size_t index) const {
  return index < _nodes.size() ? _nodes[index].get() : nullptr;
}

PhGraphNode *PhGraphContainer::findNode(const std::string &id) const {
  for (const auto &n : _nodes)
    if (n->id() == id)
      return n.get();
  return nullptr;
}

PhGraphPort *PhGraphContainer::findPortLocal(const std::string &portId) const {
  for (const auto &n : _nodes)
    if (auto *p = n->findPort(portId))
      return p;
  return nullptr;
}

bool PhGraphContainer::canConnect(const PhGraphPort *from,
                                  const PhGraphPort *to) {
  if (!from || !to || from == to)
    return false;
  if (!from->isOutput() || !to->isInput())
    return false;
  if (from->kind() != to->kind())
    return false;
  if (from->node() == to->node())
    return from->isExec();
  if (from->isExec())
    return true;

  // "signal" is not a value, it is a route the audio thread will run. `any`
  // bridges every other pair because a control value can stand in for another
  // control value, but nothing can stand in for a place in the DSP chain --
  // so this one type has to match on both sides, `any` included.
  // So it is with what is played on it, and with a picture that one scene of a
  // flow gives another.
  for (const char *route : {"signal", "events", "picture"})
    if ((from->dataType() == route) != (to->dataType() == route))
      return false;

  // A shader's pins carry no value either: what is on the wire is worked out on
  // the GPU for every pixel. Numbers of any width go into one another; a
  // texture is only a texture.
  const auto shader = [](const std::string &type) {
    return type.starts_with("float") || type == "texture2d";
  };
  if (shader(from->dataType()) || shader(to->dataType()))
    return shader(from->dataType()) && shader(to->dataType()) &&
           (from->dataType() == "texture2d") == (to->dataType() == "texture2d");

  if (from->dataType() == "any" || to->dataType() == "any" ||
      from->dataType() == to->dataType())
    return true;
  // Channels are any count of numbers, one too: what is numbers goes in, and
  // comes out as the input reads it (phValueForPin).
  const auto numbers = [](const std::string &type) {
    return type == "number" || type == "json" || type == "tensor" ||
           type == "vec2" || type == "vec3";
  };
  if ((from->dataType() == "channels" && numbers(to->dataType())) ||
      (numbers(from->dataType()) && to->dataType() == "channels"))
    return true;
  // A cloud is sent to the GPU for one that wants it there (phValueForPin). The
  // way back would have to wait for the GPU.
  if (from->dataType() == "pointCloud" && to->dataType() == "points")
    return true;
  // An asset, and a node of a scene, are on a wire as their ids.
  const auto named = [](const std::string &type) {
    return type == "asset" || type == "node";
  };
  if ((named(from->dataType()) && to->dataType() == "string") ||
      (from->dataType() == "string" && named(to->dataType())))
    return true;
  // A json value may be any of the plain ones, and each of them is one. A list
  // or an object arrives at a text pin as its JSON (PhGraphExecutor).
  const auto plain = [](const std::string &type) {
    return type == "string" || type == "number" || type == "bool";
  };
  return (from->dataType() == "json" && plain(to->dataType())) ||
         (to->dataType() == "json" && plain(from->dataType()));
}

PhGraphConnection *PhGraphContainer::connect(PhGraphPort *from,
                                             PhGraphPort *to) {
  // Normalize so callers may pass the endpoints in either order.
  if (from && to && from->isInput() && to->isOutput())
    std::swap(from, to);
  if (!canConnect(from, to))
    return nullptr;
  return addConnection(std::make_shared<PhGraphConnection>(from, to));
}

PhGraphConnection *
PhGraphContainer::addConnection(std::shared_ptr<PhGraphConnection> conn) {
  if (!conn)
    return nullptr;
  auto *raw = conn.get();
  _connections.push_back(std::move(conn));
  return raw;
}

std::shared_ptr<PhGraphConnection>
PhGraphContainer::detachConnection(PhGraphConnection *conn) {
  auto it = std::find_if(_connections.begin(), _connections.end(),
                         [conn](const auto &c) { return c.get() == conn; });
  if (it == _connections.end())
    return nullptr;
  std::shared_ptr<PhGraphConnection> owned = std::move(*it);
  _connections.erase(it);
  return owned;
}

void PhGraphContainer::removeConnection(PhGraphConnection *conn) {
  detachConnection(conn);
}

void PhGraphContainer::removeConnectionsForNode(const PhGraphNode *node) {
  for (auto *conn : connectionsForNode(node))
    removeConnection(conn);
}

std::vector<PhGraphConnection *> PhGraphContainer::connections() const {
  std::vector<PhGraphConnection *> result;
  result.reserve(_connections.size());
  for (const auto &c : _connections)
    result.push_back(c.get());
  return result;
}

std::shared_ptr<PhGraphConnection>
PhGraphContainer::connectionShared(const PhGraphConnection *conn) const {
  for (const auto &c : _connections)
    if (c.get() == conn)
      return c;
  return nullptr;
}

std::vector<PhGraphConnection *>
PhGraphContainer::connectionsForNode(const PhGraphNode *node) const {
  std::vector<PhGraphConnection *> result;
  if (!node)
    return result;
  for (const auto &c : _connections) {
    auto *from = c->fromPort();
    auto *to = c->toPort();
    if ((from && from->node() == node) || (to && to->node() == node))
      result.push_back(c.get());
  }
  return result;
}
