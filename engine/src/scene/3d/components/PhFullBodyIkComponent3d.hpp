#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhKinematicTarget3d.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

class PhNode3d;

// The ends of a figure a full-body IK puts on targets.
enum class PhFullBodyEffector : uint8_t {
  Hips,
  Head,
  LeftHand,
  RightHand,
  LeftFoot,
  RightFoot,
  Count,
};

// Puts the hands, feet, head and hips of the humanoid figure under this node on
// target nodes all at once, the whole body moving to get them there: the spine
// bends, the hips turn and go down or across, elbows and knees bend the way
// they bend (hinges, within a person's range). Reaching for the floor, the
// hips come down and the knees bend while the feet stay where they stand
// (`pinFeet`: a foot with no target stays where the pose under it puts it).
//
// Solved with phCreateKinematicsSolver's solver from the pose under it -- the
// nearest pose to it that gets there, so an animation or a retarget under it
// keeps its character. Laid over that pose in the content phase, as the other
// character IK is, with `weight` how much of it shows; what is saved is the
// pose under it.
class PH_API PhFullBodyIkComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFullBodyIkComponent3d();
  ~PhFullBodyIkComponent3d() override;

  PhFullBodyIkComponent3d(const PhFullBodyIkComponent3d &) = delete;
  PhFullBodyIkComponent3d &operator=(const PhFullBodyIkComponent3d &) = delete;

  PhRef<PhNode3d> getEffectorTarget(PhFullBodyEffector effector) const;
  void setEffectorTarget(PhFullBodyEffector effector, PhRef<PhNode3d> target);
  // Where a new target for the effector goes: on it, beside the figure (under
  // this node's parent, which the solve does not move).
  std::optional<PhKinematicTargetPlacement>
  effectorPlacement(PhFullBodyEffector effector) const;

  PhRef<PhNode3d> getHipsTarget() const;
  void setHipsTarget(PhRef<PhNode3d> target);
  PhRef<PhNode3d> getHeadTarget() const;
  void setHeadTarget(PhRef<PhNode3d> target);
  PhRef<PhNode3d> getLeftHandTarget() const;
  void setLeftHandTarget(PhRef<PhNode3d> target);
  PhRef<PhNode3d> getRightHandTarget() const;
  void setRightHandTarget(PhRef<PhNode3d> target);
  PhRef<PhNode3d> getLeftFootTarget() const;
  void setLeftFootTarget(PhRef<PhNode3d> target);
  PhRef<PhNode3d> getRightFootTarget() const;
  void setRightFootTarget(PhRef<PhNode3d> target);

  double getWeight() const;
  void setWeight(double weight);
  // Turn the hands, feet, head and hips as their targets are turned too.
  bool getMatchRotation() const;
  void setMatchRotation(bool match);
  bool getPinFeet() const;
  void setPinFeet(bool pin);
  // Let the hips move (and not only turn) to help.
  bool getMoveHips() const;
  void setMoveHips(bool move);
  // How much longer (or shorter, to its inverse) a bone may grow to get a
  // target turning cannot: 1, never.
  double getMaxStretch() const;
  void setMaxStretch(double factor);
  // The solver, by name (ProviderServer.getNames("kinematics")); empty is the
  // engine's own.
  const std::string &getProvider() const;
  void setProvider(const std::string &name);

  PhDiagnostic getStatus() const;

  void onUpdateContent() override;
  void peelPose() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};
