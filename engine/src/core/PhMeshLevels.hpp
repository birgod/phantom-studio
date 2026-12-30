#pragma once

#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>
#include <vector>

class PhMesh3d;

// A mesh with fewer triangles, to be drawn in the place of another from where
// `error`, in that one's units, is too little to see.
struct PhMeshLevel {
  std::shared_ptr<PhMesh3d> mesh;
  float error = 0.0f;
};

// Ever coarser ones of `mesh`, the finest first; none where there is little to
// gain. Each has the slots of its sub-meshes, though one may have nothing left
// to draw, and normals and texture coordinates of `mesh` itself.
//
// What hangs together is simplified, and stays where it is. Leaves, needles
// and the like, many small parts that hang on nothing, would each be gone as
// soon as they are thinner than the error, and a tree bare: of those a share is
// left out instead, and the others made larger, so that as much is covered; a
// few pixels long, each is a diamond or a tetrahedron. Branches that fall flat
// are made thicker.
//
// ⚠️ Seconds, for millions of triangles: given up, with none, once `isWanted`
// says no.
PH_API std::vector<PhMeshLevel>
phMakeMeshLevels(const PhMesh3d &mesh,
                 const std::function<bool()> &isWanted = {});
