#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Fires each time its value is another one: a cue's name, a count, a setting.
// "value" is the new one and "previous" the one before.
//
// Values are compared by what is in them, so a vector, a colour or a list that
// is made anew every frame with the same numbers is no change. Numbers, and
// those of a vector or a colour, have to move by more than `threshold` from the
// last one that counted: a slow drift counts in the end, a trembling hand does
// not. Pictures, sounds and other objects are another one when they are another
// object.
//
// What is there as the graph starts is no change. The first value to come later
// is.
class PH_API PhChangedNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhChangedNode();
  ~PhChangedNode() override;

  double threshold() const;
  void setThreshold(double threshold);

  void process() override;

protected:
  void onStart() override;
};
