#pragma once

#include <string>
#include <unordered_map>

class PhNode3d;
class PhUrdfContainer3dResource;
struct PhUrdfRobot;

// The physics of a URDF robot, on the common physics components so every
// backend simulates it: a rigid body per link that moves on its own, a joint
// to its parent, colliders, mimic joints as couplings.
//
// A link on a fixed joint has no body of its own: its colliders resolve to the
// nearest body above it and its mass is added to that body's, so a robot's
// many frame-only links (tool0, sensor mounts) cost the solver nothing. Its
// node stays, so TF still finds the frame.
struct PhUrdfPhysicsOptions {
  // The root link is pinned where it is dropped, as an arm on a table is. A
  // mobile robot clears it to move freely.
  bool fixedBase = true;

  // Whether the robot's links collide with each other. Off, as in Gazebo:
  // a CAD part collides as its convex hull, which is fatter than the part, so
  // a folded arm's links would hold each other still. Neighbours never do.
  bool selfCollision = false;

  // How far a collision mesh may stray from the URDF's, in metres, to collide
  // with a few thousand triangles rather than a CAD export's hundreds of
  // thousands (PhCollisionShapeResource::simplifyError). 0 keeps them all.
  float collisionSimplifyError = 0.0005f;

  // A servo on every joint that moves, as a robot's joints mostly are: a
  // position actuator named as the joint, which a device drives through the
  // robot's PhRobotComponent3d. URDF does not say how strong they are, so
  // these are a hobby servo's order of magnitude, stiff enough to hold up a
  // CAD-weighted arm.
  bool servos = true;
  float servoGain = 50.0f;   // N*m/rad (N/m on a slider)
  float servoDamping = 2.0f; // N*m*s/rad; also its gain as a velocity servo
  // Reflected rotor inertia: a geared servo's motor turns hundreds of times
  // per turn of its horn, and that is what keeps a light link from chattering
  // under a stiff gain.
  float servoArmature = 0.01f; // kg*m^2
};

// `links` maps each link's name to the node importUrdfScene made for it;
// `collisions` supplies the collision meshes (PhUrdfContainer3dResource::
// collisionMeshId). Joints, couplings and colliders are added under `root`.
void addUrdfPhysics(const PhUrdfRobot &robot, PhNode3d &root,
                    const std::unordered_map<std::string, PhNode3d *> &links,
                    const PhUrdfContainer3dResource &collisions,
                    const PhUrdfPhysicsOptions &options = {});
