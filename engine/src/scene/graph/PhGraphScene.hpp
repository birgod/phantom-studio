#pragma once

#include "PhApi.hpp"
#include "PhScene.hpp"
#include <memory>
#include <string>
#include <vector>

class PhGraphNode;
class PhGraphPort;
class PhGraphConnection;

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

  // Nodes (scene owns them).
  PhGraphNode *addNode(std::shared_ptr<PhGraphNode> node);
  std::shared_ptr<PhGraphNode> detachNode(PhGraphNode *node);
  void removeNode(PhGraphNode *node);
  std::vector<PhGraphNode *> getNodes() const;
  size_t getNodeCount() const;
  PhGraphNode *findNode(const std::string &id) const;
  PhGraphPort *findPort(const std::string &portId) const;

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
