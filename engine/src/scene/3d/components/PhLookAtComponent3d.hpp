#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhKinematicTarget3d.hpp"

#include <memory>
#include <optional>
#include <string>

class PhNode3d;

// Turns a node so that one of its axes points at a target: a head, an eye, a
// camera on a pan-tilt, a turret. The turn is the smallest one that does it
// (the node does not roll), no larger than `maxAngle` from the pose under it.
//
// Laid over that pose -- an animation's, or the authored one -- each step in
// the content phase, as two-bone IK is, with `weight` blending the two; what
// is saved is the pose under it.
class PH_API PhLookAtComponent3d : public PhComponent3d,
                                   public PhKinematicTargetHolder3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLookAtComponent3d();
  ~PhLookAtComponent3d() override;

  PhLookAtComponent3d(const PhLookAtComponent3d &) = delete;
  PhLookAtComponent3d &operator=(const PhLookAtComponent3d &) = delete;

  // The node that turns; empty is this component's own.
  PhRef<PhNode3d> getBone() const;
  void setBone(PhRef<PhNode3d> bone);
  PhRef<PhNode3d> getTarget() const override;
  void setTarget(PhRef<PhNode3d> target) override;
  // The bone's own axis that is to point at the target; +Z (forward) by
  // default.
  PhVector3f getAxis() const;
  void setAxis(const PhVector3f &axis);
  double getWeight() const;
  void setWeight(double weight);
  // Degrees.
  double getMaxAngle() const;
  void setMaxAngle(double degrees);

  // A target a metre out along the axis, beside the bone.
  std::optional<PhKinematicTargetPlacement> targetPlacement() const override;

  PhDiagnostic getStatus() const;

  void onUpdateContent() override;
  void peelPose() override;

protected:
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};
