#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhKinematicTarget3d.hpp"

#include <memory>
#include <optional>
#include <string>

class PhNode3d;

// An arm or a leg put on a target: `tip` (the hand, the foot) and the two bones
// above it -- its parent (the forearm, turning at the elbow) and theirs (the
// upper arm, turning at the shoulder) -- solved exactly, in closed form. The
// bones keep their lengths; a target out of reach gets the limb pointed at it,
// straight.
//
// `pole` says which way the elbow points: the limb bends in the plane through
// the shoulder, the target and the pole. Without one it bends the way it
// already does. `matchRotation` turns the tip as the target is turned too.
//
// Laid over the pose under it -- an animation's, or the authored one -- each
// step, after update() and before skins bend (the content phase); `weight`
// blends between the two. What is saved is the pose under it
// (PhPoseOverride3d), so the IK pose shown in the editor never becomes the
// character's pose.
class PH_API PhTwoBoneIkComponent3d : public PhComponent3d,
                                      public PhKinematicTargetHolder3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTwoBoneIkComponent3d();
  ~PhTwoBoneIkComponent3d() override;

  PhTwoBoneIkComponent3d(const PhTwoBoneIkComponent3d &) = delete;
  PhTwoBoneIkComponent3d &operator=(const PhTwoBoneIkComponent3d &) = delete;

  PhRef<PhNode3d> getTip() const;
  void setTip(PhRef<PhNode3d> tip);
  PhRef<PhNode3d> getTarget() const override;
  void setTarget(PhRef<PhNode3d> target) override;
  PhRef<PhNode3d> getPole() const;
  void setPole(PhRef<PhNode3d> pole);
  double getWeight() const;
  void setWeight(double weight);
  bool getMatchRotation() const;
  void setMatchRotation(bool match);
  // How long the two bones may grow to reach a target out of reach, as a
  // factor of their length -- and how short, to its inverse, to reach one
  // nearer than the limb folds: 1, not at all.
  double getMaxStretch() const;
  void setMaxStretch(double factor);

  // A target on the tip, beside the limb (under the shoulder's parent).
  std::optional<PhKinematicTargetPlacement> targetPlacement() const override;
  // A pole in front of the elbow, the way the limb bends now, as far out as
  // the upper bone is long.
  std::optional<PhKinematicTargetPlacement> polePlacement() const;

  PhDiagnostic getStatus() const;

  void onUpdateContent() override;
  void peelPose() override;

protected:
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};
