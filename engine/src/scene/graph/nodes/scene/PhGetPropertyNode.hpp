#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Source node: reads a reflected property from a graph-local or registered
// scene object onto its output port.
class PH_API PhGetPropertyNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGetPropertyNode();
  ~PhGetPropertyNode() override;

  const std::string &targetId() const;
  void setTargetId(const std::string &id);
  const std::string &property() const;
  void setProperty(const std::string &name);

  void process() override;
};
