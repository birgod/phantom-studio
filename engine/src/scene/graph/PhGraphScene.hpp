#pragma once

#include "PhApi.hpp"
#include "PhScene.hpp"
#include <memory>
#include <string>
#include <vector>

class PhGraphNode;
class PhGraphPort;
class PhGraphConnection;
class PhGraphContainer;

// A node-graph scene: a flat set of nodes linked by directed connections.
// Mirrors the Node + Serialization conventions of the 2D/3D scenes; rendering
// and editor interaction live outside the engine core.
class PH_API PhGraphScene : public PhScene {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphScene();
  ~PhGraphScene() override;

  PhGraphScene(const PhGraphScene &) = delete;
  PhGraphScene &operator=(const PhGraphScene &) = delete;
  PhGraphScene(PhGraphScene &&) = delete;
  PhGraphScene &operator=(PhGraphScene &&) = delete;

  // Root container (nodes/connections that live directly in the graph, not in
  // any group). Sub-graphs live inside PhGroupNode containers.
  PhGraphContainer &rootContainer();
  const PhGraphContainer &rootContainer() const;

  // Resolve the container for a group id (empty id = root). Returns null if the
  // id does not name a live group. Used by the editor to scope a view / edits
  // to the currently open sub-graph.
  PhGraphContainer *containerForGroup(const std::string &groupId);

  // Add / detach / remove a node in a given group (empty id = root). These
  // route through the owning host (scene or group) so lifecycle and graph /
  // parent wiring stay correct at every depth.
  PhGraphNode *addNodeToGroup(const std::string &groupId,
                              std::shared_ptr<PhGraphNode> node);
  std::shared_ptr<PhGraphNode> detachNodeFromGroup(const std::string &groupId,
                                                   PhGraphNode *node);
  void removeNodeFromGroup(const std::string &groupId, PhGraphNode *node);

  // Nodes at the root level (scene owns them).
  PhGraphNode *addNode(std::shared_ptr<PhGraphNode> node);
  std::shared_ptr<PhGraphNode> detachNode(PhGraphNode *node);
  void removeNode(PhGraphNode *node);
  std::vector<PhGraphNode *> getNodes() const;
  size_t getNodeCount() const;
  PhGraphNode *findNode(const std::string &id) const;
  // Recursive lookups across the whole group tree (ids are globally unique).
  PhGraphNode *findNodeRecursive(const std::string &id) const;
  PhGraphPort *findPort(const std::string &portId) const;
  std::vector<PhGraphNode *> getAllNodesRecursive() const;
  std::vector<PhGraphConnection *> getAllConnectionsRecursive() const;

  // Connections.
  bool canConnect(const PhGraphPort *from, const PhGraphPort *to) const;
  PhGraphConnection *connect(PhGraphPort *from, PhGraphPort *to);
  PhGraphConnection *addConnection(std::shared_ptr<PhGraphConnection> conn);
  std::shared_ptr<PhGraphConnection> detachConnection(PhGraphConnection *conn);
  void removeConnection(PhGraphConnection *conn);
  std::vector<PhGraphConnection *> getConnections() const;
  std::vector<PhGraphConnection *>
  connectionsForNode(const PhGraphNode *node) const;

  // Re-resolve connection endpoints to live ports (after load).
  void rebindConnections();

  // Evaluate nodes in dependency (topological) order.
  void process();
  void processNode(PhGraphNode *node);

  std::vector<PhObject *> collectObjects() const override;

protected:
  void onSceneLoad() override;
  void onSceneUnload() override;
  void onSceneStart() override;
  void onSceneStop() override;
  void onSceneUpdate(double deltaTime) override;
};
