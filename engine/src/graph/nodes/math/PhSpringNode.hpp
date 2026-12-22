#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Follows its value as if it hung on it by a spring: it gathers speed, goes
// past and swings back. `frequency` is how many times a second it swings, and
// `damping` how soon it stops: below 1 it overshoots, at 1 it is there as soon
// as it can be without, above 1 it is slower, and at 0 it never stops.
//
// It takes what Smooth does. It moves the same whatever the frame rate.
class PH_API PhSpringNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSpringNode();
  ~PhSpringNode() override;

  double frequency() const;
  void setFrequency(double hertz);
  double damping() const;
  void setDamping(double ratio);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
