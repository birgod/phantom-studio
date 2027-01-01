#pragma once

#include "core/PhMesh3d.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <atomic>
#include <span>
#include <vector>

// A bone as what is round it sees it: a line, in the mesh's space.
struct PhBoneLine {
  PhVector3f from;
  PhVector3f to;
};

// How much each vertex of `mesh` follows each of the bones it lies about: as
// warm as each bone alone would make it, were the surface to take in the heat
// of the nearest bone that is not behind another part of it and lead it on
// (Baran and Popović, Automatic Rigging and Animation of 3D Characters, 2007).
// So it goes over from one bone to the next as far as they are thick.
//
// A part that sees no bone, a button or an eye, follows what is next to it.
// Joints are numbers of `bones`, four at most. Empty for a mesh without
// triangles, and once `stop` is set.
PH_API std::vector<PhMesh3d::Influence>
phBoneWeights(const PhMesh3d &mesh, std::span<const PhBoneLine> bones,
              const std::atomic<bool> *stop = nullptr);
