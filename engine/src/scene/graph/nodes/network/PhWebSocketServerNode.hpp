#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Listens for a WebSocket connection on a port and exchanges text messages:
// outputs the latest received message on "data" and sends the "data" input
// when executed. Handles a single connection (a new client replaces the
// previous).
class PH_API PhWebSocketServerNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWebSocketServerNode();
  ~PhWebSocketServerNode() override;

  int port() const;
  void setPort(int port);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void publishSendResult();
};
