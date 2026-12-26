#pragma once

#include <resource/3d/PhSceneContainer3dResource.hpp>

#include <memory>
#include <string>

class PhDropServer;
class PhNode3d;
struct PhDropPayload;

// The visual resources of an MJCF model, published like any other imported
// model: repeated geoms share mesh/material resources while their stable local
// ids remain valid lookup aliases; flex visuals remain independently mutable.
// Going through a container is what lets a saved scene reference this geometry
// by id and get it back on load -- the MJCF file stays the source of truth and
// is re-read when the asset is opened, so nothing is duplicated into the scene
// file.
class PhMujocoContainer3dResource : public PhSceneContainer3dResource {
public:
  bool loadSource(const std::string &path) override;
  bool isScalable() const override { return false; }

  // Container-local ids for the visuals of geom `geomIndex`.
  static std::string meshId(int geomIndex);
  static std::string materialId(int geomIndex);
  static std::string flexMeshId(int flexIndex);
  static std::string flexMaterialId(int flexIndex);
};

// Import a MuJoCo MJCF model as a native Phantom scene subtree built on the
// common physics foundation (rigid bodies, colliders, joints) plus mesh
// visuals. The caller takes ownership of the returned root node. Returns null
// if the file is not an MJCF or fails to load.
//
// `visuals`, when given, supplies the mesh/material resources: the subtree then
// references that container's published sub-resources instead of private
// copies, which is what makes a saved scene restorable. Without it the visuals
// are built inline and are lost on reload.
//
// Coordinate handling: MuJoCo is Z-up, Phantom is Y-up. Positions, rotations,
// geometry and physics data are converted into Phantom's frame as they are
// imported; the returned root therefore has no compensating rotation.
std::unique_ptr<PhNode3d>
importMujocoScene(const std::string &path,
                  PhMujocoContainer3dResource *visuals = nullptr);

// Register the MuJoCo engine plugins shipped with this module. A scene that
// names one may reach the physics world without any MJCF having been imported.
void loadMujocoPlugins();

// Drop handler registered for MJCF extensions. Resolves the dropped file's
// asset first so the subtree references published visuals (see above), then
// builds the subtree. Exposed so the drop path itself is testable.
std::unique_ptr<PhNode3d> importMujocoDrop(const PhDropPayload &payload,
                                           PhDropServer &instancer);
