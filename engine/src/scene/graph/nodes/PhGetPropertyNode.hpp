#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>
#include <string>

// Source node: reads a reflected property of any object (resolved by id via
// PhObjectRegistry, including objects in other scenes) onto its output port.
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
