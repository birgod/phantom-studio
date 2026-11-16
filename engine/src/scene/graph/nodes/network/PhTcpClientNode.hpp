#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

class PhNetworkServer;

// Connects to a TCP server (address/port) and exchanges newline-framed text:
// sends the "data" input when executed and outputs the latest received line on
// "data". Connection is established once on start.
class PH_API PhTcpClientNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTcpClientNode();
  ~PhTcpClientNode() override;

  const std::string &address() const;
  void setAddress(const std::string &address);
  int port() const;
  void setPort(int port);

  void setNetworkServer(PhNetworkServer *server);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void publishSendResult();
};
