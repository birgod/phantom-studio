#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// A control on a panel -- a button, a slider -- of this scene or of another:
// "value" is where it is, "changed" fires on a step in which it moved, and
// "pressed" and "released" on the steps a hand came and went, both when it was
// tapped between two.
class PH_API PhControlNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhControlNode();
  ~PhControlNode() override;

  // The layer it is on, or the control itself.
  const std::string &targetId() const;
  void setTargetId(const std::string &id);

  void process() override;

protected:
  void onStart() override;
};
