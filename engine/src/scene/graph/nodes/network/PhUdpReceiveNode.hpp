#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

class PhNetworkServer;

// Source node: subscribes to UDP datagrams on a port via PhNetworkServer (the
// socket is shared across scenes, so multiple graphs can receive from the same
// port) and outputs the most recent packet on "data" (payload) and "from"
// (sender "ip:port").
class PH_API PhUdpReceiveNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhUdpReceiveNode();
  ~PhUdpReceiveNode() override;

  int port() const;
  void setPort(int port);

  // Optional dependency injection (testing). Defaults to the engine's
  // PhNetworkServer when unset.
  void setNetworkServer(PhNetworkServer *server);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
