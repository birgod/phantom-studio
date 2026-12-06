#pragma once

#include "core/PhRef.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhPhysicsSettingsResource.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

class PhJointComponent3d;
class PhTendonComponent3d;
class PhRigidBodyComponent3d;
class PhDeformableComponent3d;

// Drives a joint, tendon, body adhesion, slider-crank transmission or the twist
// of a rod through the physics backend. `control` flows through the scene
// snapshot each step.
class PH_API PhActuatorComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhActuatorComponent3d();
  ~PhActuatorComponent3d() override;

  PhActuatorComponent3d(const PhActuatorComponent3d &) = delete;
  PhActuatorComponent3d &operator=(const PhActuatorComponent3d &) = delete;

  PhRef<PhJointComponent3d> getTargetJoint() const;
  void setTargetJoint(PhRef<PhJointComponent3d> joint);

  // Drive a tendon instead of a joint (a cable-driven mechanism). Whichever of
  // the transmissions is set last is the one that acts.
  PhRef<PhTendonComponent3d> getTargetTendon() const;
  void setTargetTendon(PhRef<PhTendonComponent3d> tendon);

  // Drive a body's adhesion instead of a coordinate: the actuator makes the
  // body's geoms stick to whatever they are near, scaled by `gain` and control.
  PhRef<PhRigidBodyComponent3d> getTargetBody() const;
  void setTargetBody(PhRef<PhRigidBodyComponent3d> body);

  // Twist one edge of a 1D deformable about itself (a rod or belt turned at
  // its end). Only a backend with rod twist acts on it.
  PhRef<PhDeformableComponent3d> getTargetDeformable() const;
  void setTargetDeformable(PhRef<PhDeformableComponent3d> deformable);
  int getTwistEdge() const;
  void setTwistEdge(int edge);

  const PhPhysicsSliderCrankDesc &getSliderCrank() const;
  void setSliderCrank(PhPhysicsSliderCrankDesc transmission);
  void renderGizmo(const PhEditorDrawContext &context) override;

  PhPhysicsActuatorType getActuatorType() const;
  void setActuatorType(PhPhysicsActuatorType type);

  float getGear() const;
  void setGear(float gear);

  // Servo feedback gain, or adhesion strength for a Body target.
  float getGain() const;
  void setGain(float gain);

  float getDamping() const;
  void setDamping(float damping);

  // Force exerted whatever the control.
  float getBias() const;
  void setBias(float bias);

  const PhPhysicsMuscleDesc &getMuscle() const;
  void setMuscle(PhPhysicsMuscleDesc muscle);

  float getControlMin() const;
  void setControlMin(float value);

  float getControlMax() const;
  void setControlMax(float value);

  // What the actuator can exert, whatever it is asked for. Equal bounds leave
  // it unlimited.
  float getForceMin() const;
  void setForceMin(float value);
  float getForceMax() const;
  void setForceMax(float value);

  // The speed (of the joint, times gear) at which a motor's force range has
  // shrunk to nothing in the direction it moves, linearly from the full range
  // at rest: an electric servo's torque-speed line. 0 = no such limit.
  float getNoLoadSpeed() const;
  void setNoLoadSpeed(float value);

  // The force and torque one unit of control exerts on the target body, in
  // this node's frame and applied where this node is. Stating either makes a
  // body target a wrench instead of adhesion.
  PhVector3f getForceGear() const;
  void setForceGear(const PhVector3f &gear);
  PhVector3f getTorqueGear() const;
  void setTorqueGear(const PhVector3f &gear);

  // Backend-specific control law standing in for the built-in one. Ignored
  // by a backend it was not written for.
  PhRef<PhPhysicsSettingsResource> getSettings() const;
  void setSettings(PhRef<PhPhysicsSettingsResource> settings);

  float getControl() const;
  void setControl(float value);
};
