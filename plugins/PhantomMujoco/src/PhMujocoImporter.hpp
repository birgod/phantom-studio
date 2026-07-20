#pragma once

#include <PhSceneContainer3dResource.hpp>
#include <string>

class PhAssetInstancer;
class PhNode3d;
struct PhDropPayload;

// The visual resources of an MJCF model, published like any other imported
// model: one mesh + material per geom, under stable ids. Going through a
// container is what lets a saved scene reference this geometry by id and get it
// back on load -- the MJCF file stays the source of truth and is re-read when
// the asset is opened, so nothing is duplicated into the scene file.
class PhMujocoContainer3dResource : public PhSceneContainer3dResource {
public:
  bool loadSource(const std::string &path) override;

  // Container-local ids for the visuals of geom `geomIndex`.
  static std::string meshId(int geomIndex);
  static std::string materialId(int geomIndex);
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
// Coordinate handling: MuJoCo is Z-up, Phantom is Y-up. The returned root
// carries a single basis-change rotation (Rx(-90)); every descendant uses
// MuJoCo's native local transforms, so the change propagates through the tree.
PhNode3d *importMujocoScene(const std::string &path,
                            PhMujocoContainer3dResource *visuals = nullptr);

// Drop handler registered for MJCF extensions. Resolves the dropped file's
// asset first so the subtree references published visuals (see above), then
// builds the subtree. Exposed so the drop path itself is testable.
PhNode3d *importMujocoDrop(const PhDropPayload &payload,
                           PhAssetInstancer &instancer);
