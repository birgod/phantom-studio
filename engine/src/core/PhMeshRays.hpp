#pragma once

#include "core/PhMesh3d.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <limits>
#include <vector>

// Where a ray first meets a mesh.
struct PhMeshRayHit {
  float t = -1.0f; // along the direction as it was given; negative: nowhere
  uint32_t materialSlot = 0;
  // As the triangle's winding faces, and as long as it comes.
  PhVector3f normal = PhVector3f::UnitY();
  PhVector2f uv = PhVector2f::Zero();
};

// Where the triangles of a mesh are, so that a ray tries a few hundred of them
// and not millions. Of runs of them as they are in the mesh, which mostly are
// next to each other: made in little more time than one ray needs without it,
// and some 3 bytes a triangle. It knows no more of the mesh than that: each
// call is to be given the same one, as it was.
class PH_API PhMeshRays {
public:
  // Of one that has triangles (PhMesh3d::Topology).
  explicit PhMeshRays(const PhMesh3d &mesh);

  // The nearest, no further than `farthest`; of two at the same place, the one
  // that comes first in the mesh.
  PhMeshRayHit
  nearest(const PhMesh3d &mesh, const PhVector3f &origin,
          const PhVector3f &direction,
          float farthest = std::numeric_limits<float>::infinity()) const;
  // The same by trying all of them.
  static PhMeshRayHit
  nearestOfAll(const PhMesh3d &mesh, const PhVector3f &origin,
               const PhVector3f &direction,
               float farthest = std::numeric_limits<float>::infinity());

  size_t bytes() const {
    return _runs.size() * sizeof(Run) + _nodes.size() * sizeof(Node);
  }

private:
  // Triangles that follow each other in one sub-mesh.
  struct Run {
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    uint32_t vertexOffset = 0;
    uint32_t materialSlot = 0;
  };
  struct Box {
    float min[3];
    float max[3];
  };
  struct Node {
    Box box;
    // A run, or the second of its two; the first comes right after it.
    uint32_t next = 0;
    bool isRun = false;
  };

  static std::vector<Run> runsOf(const PhMesh3d &mesh, uint32_t most);
  void build(std::vector<uint32_t> &order, const std::vector<Box> &boxes,
             size_t first, size_t count);

  std::vector<Run> _runs;
  std::vector<Node> _nodes;

  friend struct PhMeshRayTest;
};
