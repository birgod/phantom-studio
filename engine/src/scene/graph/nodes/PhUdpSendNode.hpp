#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>
#include <string>

// Sink node: sends the value on its "data" input as a UDP datagram to a target
// address/port. By default it sends only when the value changes (empty/unchanged
// frames are skipped) so a per-frame source does not flood the network.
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
  bool sendOnChange() const;
  void setSendOnChange(bool enable);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
