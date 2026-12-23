#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// One set of channels of several values. `inputNames` names the inputs, and
// what has no names of its own is named after the one it came in at
// (PhChannels::from): a number `fader`, a vector position.x, a list of numbers
// dmx1 and dmx2. A name that is there already gets a number: level_2.
class PH_API PhMergeChannelsNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMergeChannelsNode();
  ~PhMergeChannelsNode() override;

  const std::string &inputNames() const;
  void setInputNames(const std::string &names);

  PhDiagnostic status() const;

  void process() override;

private:
  void syncPins();
  PhGraphPort *pinNamed(const std::string &name) const;
};
