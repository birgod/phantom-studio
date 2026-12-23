#pragma once

#include "core/PhColor.hpp"
#include "core/PhMesh3d.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

// A mesh as rows of numbers, and rows of numbers as a mesh: a point each, and
// for a face the rows its corners are.
namespace PhMeshRows {

using Mesh = std::shared_ptr<PhMesh3d>;
using Face = std::array<uint32_t, 3>;

struct PH_API Points {
  std::vector<PhVector3f> at;
  // Each as many as there are points, or none. Without normals they are worked
  // out, without colours all is white, and without texture coordinates a
  // picture lies on it as it does on whatever was never laid out.
  std::vector<PhVector3f> normals;
  std::vector<PhVector2f> texCoords;
  std::vector<PhColor> colors;
};

struct PH_API Look {
  // Smooth but for the edges that bend more than this.
  float creaseDegrees = 180.0f;
  // It faces the other way.
  bool flip = false;
};

// Faces of rows there are none of are left out; `lost` is how many.
PH_API Mesh faces(const Points &points, std::span<const Face> faces,
                  const Look &look, size_t *lost = nullptr);

// Each point joined to the next, and to the one a row on: a sheet, facing up
// where a row goes along X and the rows along Z. Closed one way it is a tube,
// both ways a ring. Points that fill no row are left out; empty where there are
// not two rows of two.
PH_API Mesh grid(const Points &points, int across, bool closesAcross,
                 bool closesDown, const Look &look);

// From one point to the next.
PH_API Mesh line(const Points &points, bool closes);

// The points of a mesh, and its faces: every vertex, or one for each place
// there is, which faces share across an edge that is hard or a seam.
PH_API Points pointsOf(const PhMesh3d &mesh, bool onePerPlace,
                       std::vector<Face> *faces = nullptr);

} // namespace PhMeshRows
