#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// Some of the channels, by their names (PhChannelPattern), in the order they
// are asked for: "master fader*" is the master first. `status` says which name
// there is no channel of.
class PH_API PhSelectChannelsNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSelectChannelsNode();
  ~PhSelectChannelsNode() override;

  const std::string &channels() const;
  void setChannels(const std::string &channels);

  PhDiagnostic status() const;

  void process() override;
};
