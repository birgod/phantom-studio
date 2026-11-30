#pragma once

#include <core/PhDiagnostic.hpp>
#include <core/PhRef.hpp>
#include <scene/3d/PhComponent3d.hpp>

#include <memory>

class PhNode3d;

// Turns a VRM avatar's eyes to look at `target` (a camera, a person), as far
// as its look-at ranges let them -- or, for an avatar that looks with its
// expressions, shows lookLeft / lookUp ones (PhVrmExpressionsComponent3d).
// Without a target the eyes are left as the pose under has them (a device's,
// through a retarget).
//
// On the avatar's root, in the late content pass: from where the head ends up
// after the retarget and IK. The eyes are laid over the pose and never saved.
class PhVrmLookAtComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVrmLookAtComponent3d();
  ~PhVrmLookAtComponent3d() override;

  PhVrmLookAtComponent3d(const PhVrmLookAtComponent3d &) = delete;
  PhVrmLookAtComponent3d &operator=(const PhVrmLookAtComponent3d &) = delete;

  PhRef<PhNode3d> getTarget() const;
  void setTarget(PhRef<PhNode3d> target);

  // Where the target was from between the eyes, last step, in degrees: yaw
  // towards the avatar's left, pitch down.
  double getYaw() const;
  double getPitch() const;
  PhDiagnostic getStatus() const;

  // Works the gaze out and lays it on, once a step.
  void look();

  bool hasLiveContent() const override;
  void lateUpdateContent() override;
  void peelPose() override;

protected:
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};
