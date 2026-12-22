#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Fires as its condition starts to hold, and as it ends: the door opens, the
// fader is past the middle, somebody stands on the mat. What turns a value into
// a pulse.
//
// A condition that flickers is steadied by holdTime and releaseTime: it has to
// hold, or not to, for so long without a break before it counts. "progress" is
// how far that is, from 0 (it does not hold) to 1 (it does).
//
// With `toggle` each time it starts to hold turns "active" over, and that it
// ends does nothing: a button that switches a light on, and off again.
//
// What holds already as the graph starts is no change, and fires only with
// `fireAtStart`. A condition without a value does not hold.
class PH_API PhWhenNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWhenNode();
  ~PhWhenNode() override;

  double holdTime() const;
  void setHoldTime(double seconds);
  double releaseTime() const;
  void setReleaseTime(double seconds);
  bool toggle() const;
  void setToggle(bool toggle);
  bool fireAtStart() const;
  void setFireAtStart(bool fire);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
