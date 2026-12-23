#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// So many pulses for one, `interval` seconds apart: the first at once, and at
// most one a frame, as everything in a graph runs once a frame. A list that is
// to be gone through at once is for a For Each.
class PH_API PhRepeatNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRepeatNode();
  ~PhRepeatNode() override;

  double interval() const;
  void setInterval(double seconds);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;
};
