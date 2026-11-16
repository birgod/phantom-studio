#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhKinematicTarget3d.hpp"

#include <map>
#include <memory>
#include <string>

class PhNode3d;

// Keeps a robot's tip on a target: the joints below this node (hinges and
// sliders, PhJointComponent3d) are solved so that `tip` reaches where `target`
// is -- and, as far as `rotationWeight` asks, turned as it is. Move the target
// with the gizmo and the arm follows; "Create IK Target" in the card menu puts
// one where the tip is.
//
// Who carries the answer out depends on who owns the joints:
//
//   - In the editor, or while no robot runs here, this poses the joint nodes
//     from their zeros. Their zeros stay what is saved (PhNode3d::savedPose),
//     so a pose IK shows is never written as the robot's new zero.
//   - While this node's PhRobotComponent3d runs, the joints are the robot's:
//     they are left alone, solved from where they are, and with `driveDevice`
//     the answer goes to the device's actuators, as a graph's commands would --
//     the simulation, or the robot itself.
//
// Solved when the target, the robot or a setting changes, after update() and
// before the scene is drawn (the content phase, which also runs while stopped).
class PH_API PhInverseKinematicsComponent3d : public PhComponent3d,
                                              public PhKinematicTargetHolder3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhInverseKinematicsComponent3d();
  ~PhInverseKinematicsComponent3d() override;

  PhInverseKinematicsComponent3d(const PhInverseKinematicsComponent3d &) =
      delete;
  PhInverseKinematicsComponent3d &
  operator=(const PhInverseKinematicsComponent3d &) = delete;

  PhRef<PhNode3d> getTip() const;
  void setTip(PhRef<PhNode3d> tip);
  PhRef<PhNode3d> getTarget() const override;
  void setTarget(PhRef<PhNode3d> target) override;
  // On the tip, beside the robot: moving the robot does not move it.
  std::optional<PhKinematicTargetPlacement> targetPlacement() const override;

  double getRotationWeight() const;
  void setRotationWeight(double weight);
  double getTolerance() const;
  void setTolerance(double metres);
  double getAngleTolerance() const;
  void setAngleTolerance(double degrees);
  const std::string &getProvider() const;
  void setProvider(const std::string &name);
  bool getDriveDevice() const;
  void setDriveDevice(bool drive);
  // How many nodes above the tip turn freely, as a skeleton's bones do (ball
  // joints); 0 for a robot, whose joint components say how it moves.
  int getBones() const;
  void setBones(int bones);

  // The last answer: whether the tip got there, each joint's coordinate by
  // name (radians, metres), and what happened in words.
  bool isReached() const;
  std::map<std::string, double> getCoordinates() const;
  PhDiagnostic getStatus() const;

  void onUpdateContent() override;

protected:
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};
