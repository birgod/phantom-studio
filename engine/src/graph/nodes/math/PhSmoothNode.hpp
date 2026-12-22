#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Follows its value a little behind, so that one that jumps glides instead: a
// fader over the network, a level, a colour. After `riseTime` 95 % of the way
// up is done, and after `fallTime` of the way down; 0 goes there at once.
//
// A number, or each of a vector's, a colour's or a rotation's, which goes the
// short way round. A truth value fades between 0 and 1. Anything else comes
// through as it is. What it gives starts at the first value there is.
//
// For the jitter of a sensor see One Euro, which lets go as the value moves.
class PH_API PhSmoothNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSmoothNode();
  ~PhSmoothNode() override;

  double riseTime() const;
  void setRiseTime(double seconds);
  double fallTime() const;
  void setFallTime(double seconds);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
