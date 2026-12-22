#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhNetworkServer;

// OSC messages arriving on a UDP port, those whose address matches `address`
// (an OSC pattern: /fader/*, /{a,b}/x; empty takes all). Every message is
// read, not only the newest datagram, so nothing in a bundle or between two
// steps is lost: `count` says how many matched since the last step, and the
// values are the last one's.
//
// The port is shared (PhNetworkServer), so several nodes and scenes listen to
// one port, each for its own addresses.
class PH_API PhOscReceiveNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOscReceiveNode();
  ~PhOscReceiveNode() override;

  int port() const;
  void setPort(int port);
  const std::string &address() const;
  void setAddress(const std::string &pattern);
  // Takes on the address of the next message that comes, whatever it is, and
  // is off again.
  bool learn() const;
  void setLearn(bool learn);

  // Testing: a server other than the engine's.
  void setNetworkServer(PhNetworkServer *server);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
