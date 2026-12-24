#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/nodes/device/PhSensorNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// The named numbers of a device: a Serial Values', a Graph Values', or either's
// recording. All of them as channels, and those `outputNames` asks for each on
// a pin of its own, as what they were made of: position.x and position.y are
// the vector position again.
class PH_API PhValuesSensorNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhValuesSensorNode();
  ~PhValuesSensorNode() override;

  const std::string &outputNames() const;
  void setOutputNames(const std::string &names);

  PhDiagnostic status() const;

  void process() override;

private:
  void syncPins();
};
