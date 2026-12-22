#pragma once

#include "animation/PhAnimationChannel.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Gives the height of a drawn curve at `x`: a fader that starts gently, a
// sensor put straight. The curve goes from 0 to 1 and is held beyond its ends;
// Map brings another range to that. Without keys, `x` comes through.
class PH_API PhCurveMapNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCurveMapNode();
  ~PhCurveMapNode() override;

  const PhAnimationChannel &curve() const;
  void setCurve(const PhAnimationChannel &curve);

  void process() override;
};
