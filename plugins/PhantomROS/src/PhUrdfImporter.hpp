#pragma once

#include "PhUrdfPhysics.hpp"
#include <PhSceneContainer3dResource.hpp>
#include <string>

class PhDropServer;
class PhNode3d;
struct PhDropPayload;
struct PhUrdfPose;

// The meshes and materials of a URDF robot, published like any other imported
// model: every visual's mesh and its materials, and every collision mesh,
// under ids made from the link's name, so a saved scene finds them again by
// id. Uses of the same mesh file at the same scale share one mesh; the ids
// stay valid aliases. The URDF stays the source of truth and is re-read when
// the asset is opened, the mesh files with it.
class PhUrdfContainer3dResource : public PhSceneContainer3dResource {
public:
  bool loadSource(const std::string &path) override;

  // Container-local ids for the `index`th visual of `link`, and for the
  // material drawing its sub-mesh `slot`.
  static std::string visualMeshId(const std::string &link, int index);
  static std::string visualMaterialId(const std::string &link, int index,
                                      int slot);
  // The `index`th collision mesh of `link`, for one that is a mesh file.
  static std::string collisionMeshId(const std::string &link, int index);
};

// Import a URDF robot as a scene subtree: a node per link, named as the link
// so TF frames find it (see PhRosTfComponent3d), posed by its joint at a
// coordinate of zero, with its visuals beneath it and its physics on it
// (PhUrdfPhysics). The caller takes ownership of the returned root. Null if
// the file is not a URDF or fails to parse.
//
// `resources`, when given, supplies the mesh/material resources, which is
// what makes a saved scene restorable; without it they are built privately.
//
// Axes are ROS's (PhRosAxes): a robot's forward is the scene's +z, its up +y.
PhNode3d *importUrdfScene(const std::string &path,
                          PhUrdfContainer3dResource *resources = nullptr,
                          const PhUrdfPhysicsOptions &physics = {});

// Poses a node as a URDF <origin> says, in its parent's frame.
void setUrdfPose(PhNode3d &node, const PhUrdfPose &pose);

// Import as a drop does: `path` names an asset (whose published resources the
// subtree then references, so a saved scene restores it) or a plain file.
PhNode3d *importUrdf(const std::string &path, PhDropServer &drops,
                     const PhUrdfPhysicsOptions &physics = {});

// Drop handler registered for .urdf.
PhNode3d *importUrdfDrop(const PhDropPayload &payload, PhDropServer &instancer);
