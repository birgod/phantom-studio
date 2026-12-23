#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// What Integrate does at the ends of its range.
enum class PhIntegrateLimit {
  None,
  Clamp,    // stops there
  Loop,     // goes on from the other end
  PingPong, // turns back
};

// Adds its value up over time, as so much a second: a speed becomes a way, a
// stick held to one side turns further. The opposite of Rate, and what
// TouchDesigner calls Speed.
//
// It takes a number, a vector, a colour or channels, each of which adds up by
// itself, from `start` as the scene starts and at each `reset`. Between two
// frames the value is taken to have gone straight from one to the other, so
// the frame rate makes no difference to speak of.
class PH_API PhIntegrateNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhIntegrateNode();
  ~PhIntegrateNode() override;

  double start() const;
  void setStart(double value);
  PhIntegrateLimit limit() const;
  void setLimit(PhIntegrateLimit limit);
  double minValue() const;
  void setMinValue(double value);
  double maxValue() const;
  void setMaxValue(double value);

  void process() override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
