#pragma once

#include <map>
#include <string>
#include <vector>

#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdShade/material.h>

class PhColliderComponent3d;
class PhNode3d;
class PhPhysicsMaterialResource;
class PhMesh3d;

// Writes the bodies, colliders and joints of a scene (UsdPhysics) onto the
// prims its nodes are.
class PhUsdPhysicsWriter {
public:
  // `root` is what they are under.
  PhUsdPhysicsWriter(pxr::UsdStageRefPtr stage, pxr::SdfPath root,
                     std::map<std::string, int> &leftOut);

  // Whether a node has colliders, which go under its prim.
  static bool collides(const PhNode3d &node);
  // Whether a node is a body of its own, wherever the one above it goes.
  static bool isBody(const PhNode3d &node);
  void add(const PhNode3d &node, const pxr::SdfPath &path);
  // What is between the bodies, once all are there.
  void finish();

private:
  void addBody(const PhNode3d &node, const pxr::UsdPrim &prim);
  void addCollider(const PhNode3d &node, const PhColliderComponent3d &collider,
                   const pxr::SdfPath &under);
  // The prims that filter for a body: itself, or its colliders where it never
  // moves and so is none in the stage.
  pxr::SdfPathVector partsOf(const std::string &body) const;
  void addJoints(const PhNode3d &node, const pxr::SdfPath &path);
  void bind(const pxr::UsdPrim &prim, const PhPhysicsMaterialResource &from);

  pxr::UsdStageRefPtr _stage;
  pxr::SdfPath _root;
  std::map<std::string, int> &_leftOut;
  std::vector<std::pair<const PhNode3d *, pxr::SdfPath>> _nodes;
  std::map<std::string, pxr::SdfPath> _bodies;          // by the component's id
  std::map<std::string, pxr::SdfPathVector> _colliders; // by their body's id
  std::map<std::string, pxr::UsdShadeMaterial> _surfaces;
  bool _hasScene = false;
};
