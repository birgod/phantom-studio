#pragma once

#include "core/PhRef.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"

#include <optional>
#include <string>

class PhNode3d;

// Where a new target node goes: its place in the world, the node it hangs
// under -- somewhere the solve does not move, or the target would chase
// itself -- and its name.
struct PH_API PhKinematicTargetPlacement {
  PhMatrix4f world = PhMatrix4f::Identity();
  PhNode3d *parent = nullptr;
  std::string name;
};

// A component that keeps something on a target node (IK, two-bone IK, look
// at): what Create IK Target (PhCreateIkTargetCommand) asks of it.
class PH_API PhKinematicTargetHolder3d {
public:
  virtual ~PhKinematicTargetHolder3d() = default;

  virtual PhRef<PhNode3d> getTarget() const = 0;
  virtual void setTarget(PhRef<PhNode3d> target) = 0;
  // Nothing while the component cannot say (no tip chosen yet).
  virtual std::optional<PhKinematicTargetPlacement> targetPlacement() const = 0;
};
