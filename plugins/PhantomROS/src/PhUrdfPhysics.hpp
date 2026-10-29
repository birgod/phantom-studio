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
};

// `links` maps each link's name to the node importUrdfScene made for it;
// `collisions` supplies the collision meshes (PhUrdfContainer3dResource::
// collisionMeshId). Joints, couplings and colliders are added under `root`.
void addUrdfPhysics(const PhUrdfRobot &robot, PhNode3d &root,
                    const std::unordered_map<std::string, PhNode3d *> &links,
                    const PhUrdfContainer3dResource &collisions,
                    const PhUrdfPhysicsOptions &options = {});
