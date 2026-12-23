#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// The mouse and the fingers on a node of a 3D or a 2D scene, this graph's or
// another's, while that plays: on what the node shows, or anything below it
// does. "entered" and "left" fire as the first comes over it and the last goes,
// "pressed" and "released" on the steps one takes hold of it and lets go, both
// when it was tapped between two steps.
class PH_API PhTouchNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTouchNode();
  ~PhTouchNode() override;

  const std::string &targetId() const;
  void setTargetId(const std::string &id);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
