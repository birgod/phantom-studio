#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>
#include <string>

class PhNetworkServer;

// Connects to a TCP server (address/port) and exchanges newline-framed text:
// sends the "data" input (on change) and outputs the latest received line on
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
  bool sendOnChange() const;
  void setSendOnChange(bool enable);

  void setNetworkServer(PhNetworkServer *server);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
