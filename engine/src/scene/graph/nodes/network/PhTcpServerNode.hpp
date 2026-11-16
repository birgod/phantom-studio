#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

class PhNetworkServer;

// Listens on a TCP port and exchanges newline-framed text with a connected
// client: outputs the latest received line on "data" and sends the "data" input
// when executed. Handles a single connection (a new client replaces the
// previous).
class PH_API PhTcpServerNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTcpServerNode();
  ~PhTcpServerNode() override;

  int port() const;
  void setPort(int port);

  void setNetworkServer(PhNetworkServer *server);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void onAcceptable();
  void publishSendResult();
};
