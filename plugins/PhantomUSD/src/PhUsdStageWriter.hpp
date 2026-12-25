#pragma once

#include "math/PhQuaternion.hpp"
#include "math/PhTransform.hpp"
#include "math/PhVector.hpp"
#include "PhUsdFrame.hpp"

#include <filesystem>
#include <map>
#include <string>

#include <Eigen/Geometry>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/xformable.h>

class PhMesh3d;
class PhNode3d;

// Out of the engine's frame into a right-handed one with Y up, as
// ph3dMirrorDepth brings what is read into it: a place or a way, what turns
// something, a rotation, a transform.
inline Eigen::Vector3f phUsdOutOf(const PhVector3f &v) {
  return Eigen::Vector3f(v.x(), v.y(), -v.z());
}
inline Eigen::Vector3f phUsdTurnOutOf(const PhVector3f &v) {
  return Eigen::Vector3f(-v.x(), -v.y(), v.z());
}
inline Eigen::Quaternionf phUsdOutOf(const PhQuaternionf &q) {
  return Eigen::Quaternionf(q.w(), -q.x(), -q.y(), q.z());
}
inline Eigen::Matrix4f phUsdOutOf(const Eigen::Matrix4f &matrix) {
  const Eigen::Vector4f mirror(1.0f, 1.0f, -1.0f, 1.0f);
  return mirror.asDiagonal() * matrix * mirror.asDiagonal();
}

// Puts a prim where a transform of the engine's says, from its parent.
void phUsdPlace(const pxr::UsdGeomXformable &prim, const PhTransformf &at);
// The same of a transform that is out of it already, sheared or not.
void phUsdPlace(const pxr::UsdGeomXformable &prim, const Eigen::Matrix4f &at);
// The points and triangles of a mesh, with none of what they look like.
void phUsdWriteFaces(const PhMesh3d &mesh, const pxr::UsdGeomMesh &to);

struct PhUsdStageWriting {
  std::string name;               // of the prim it is all under
  std::filesystem::path pictures; // the folder they go into
  std::string from;               // what the stage calls that folder
};

// A stage of a node and what is under it, in metres; of a scene's root, what is
// under it. What it has no place for is counted in `leftOut`, by what it is.
pxr::UsdStageRefPtr phUsdWriteStage(const PhNode3d &root,
                                    const PhUsdStageWriting &options,
                                    std::map<std::string, int> &leftOut);
