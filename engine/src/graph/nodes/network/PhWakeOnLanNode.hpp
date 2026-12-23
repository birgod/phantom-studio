#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

// Wakes computers by the network when triggered (PhWakeOnLan). `done` says that
// the packets went out, not that a computer came on: none answers.
class PH_API PhWakeOnLanNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWakeOnLanNode();
  ~PhWakeOnLanNode() override;

  const std::vector<std::string> &macAddresses() const;
  void setMacAddresses(const std::vector<std::string> &addresses);
  const std::string &address() const;
  void setAddress(const std::string &address);
  int port() const;
  void setPort(int port);

  void process() override;
  std::string failureMessage() const override;
};
