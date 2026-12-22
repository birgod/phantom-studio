#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

class PhGraphNode;
class PhGraphPort;
class PhGraphConnection;

// Owns a flat set of nodes linked by directed connections. Both PhGraph
// (the graph root) and PhContainerNode (a nested sub-graph) hold one of these,
// so the structural node/connection logic lives in a single place. Lifecycle
// (load/start) and graph/parent wiring are the owner's responsibility; the
// container only stores and links.
class PH_API PhGraphContainer {
public:
  PhGraphContainer();
  ~PhGraphContainer();

  PhGraphContainer(const PhGraphContainer &) = delete;
  PhGraphContainer &operator=(const PhGraphContainer &) = delete;

  // Nodes (owned). addNode/detachNode do not drive lifecycle.
  PhGraphNode *addNode(std::shared_ptr<PhGraphNode> node);
  std::shared_ptr<PhGraphNode> detachNode(PhGraphNode *node);
  // Puts a node of it at `index` among the others, the last place past the
  // end: their order is the one they are saved in.
  void moveNode(const PhGraphNode *node, size_t index);
  std::vector<PhGraphNode *> nodes() const;
  std::shared_ptr<PhGraphNode> nodeShared(const PhGraphNode *node) const;
  size_t nodeCount() const;
  // Null past the end.
  PhGraphNode *nodeAt(size_t index) const;
  PhGraphNode *findNode(const std::string &id) const;
  PhGraphPort *findPortLocal(const std::string &portId) const;

  // Connections.
  static bool canConnect(const PhGraphPort *from, const PhGraphPort *to);
  PhGraphConnection *connect(PhGraphPort *from, PhGraphPort *to);
  PhGraphConnection *addConnection(std::shared_ptr<PhGraphConnection> conn);
  std::shared_ptr<PhGraphConnection> detachConnection(PhGraphConnection *conn);
  void removeConnection(PhGraphConnection *conn);
  void removeConnectionsForNode(const PhGraphNode *node);
  std::vector<PhGraphConnection *> connections() const;
  std::shared_ptr<PhGraphConnection>
  connectionShared(const PhGraphConnection *conn) const;
  std::vector<PhGraphConnection *>
  connectionsForNode(const PhGraphNode *node) const;

private:
  std::vector<std::shared_ptr<PhGraphNode>> _nodes;
  std::vector<std::shared_ptr<PhGraphConnection>> _connections;
};
