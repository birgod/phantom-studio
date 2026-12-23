#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

enum class PhCounterEnd {
  Wrap,   // on from the other end
  Stop,   // stays there
  Bounce, // back the way it came
};

// Counts pulses, a `step` with each: by ones, by any number, or down with one
// below 0. With limits it goes from one to the other, and `end` fires as it
// would go beyond one.
class PH_API PhCounterNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCounterNode();
  ~PhCounterNode() override;

  // What it starts at, and goes back to with `reset`.
  double from() const;
  void setFrom(double from);
  bool limited() const;
  void setLimited(bool limited);
  double to() const;
  void setTo(double to);
  PhCounterEnd atEnd() const;
  void setAtEnd(PhCounterEnd what);

  void process() override;

protected:
  void onStart() override;
};
