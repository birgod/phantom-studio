#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Action node: writes the value on its input into a reflected property of a
// graph-local or registered scene object. Runtime writes are applied directly
// (not as undo commands).
class PH_API PhSetPropertyNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSetPropertyNode();
  ~PhSetPropertyNode() override;

  const std::string &targetId() const;
  void setTargetId(const std::string &id);
  const std::string &property() const;
  void setProperty(const std::string &name);

  void process() override;

private:
  void publishResult();
};
