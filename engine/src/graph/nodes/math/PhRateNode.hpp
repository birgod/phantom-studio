#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// How fast its value changes, a second: `rate` for a number or each of a
// vector's or a colour's, `speed` as one number that is never negative, a
// vector's length.
//
// It is measured over the last `window` seconds. A sensor that gives a value
// every other frame moves in jumps, and from one frame to the next its rate
// would be nothing and then twice too much.
class PH_API PhRateNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRateNode();
  ~PhRateNode() override;

  double window() const;
  void setWindow(double seconds);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
