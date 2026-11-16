#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Action node: sends the value on its "data" input as a UDP datagram to a
// target address/port when executed.
class PH_API PhUdpSendNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhUdpSendNode();
  ~PhUdpSendNode() override;

  const std::string &address() const;
  void setAddress(const std::string &address);
  int port() const;
  void setPort(int port);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void publishResult();
};
