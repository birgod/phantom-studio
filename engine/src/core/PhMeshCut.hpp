#pragma once

#include "core/PhMesh3d.hpp"
#include "math/PhAABB.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

class PhViewOccluders;

// Some triangles of a sub-mesh (0 where there are none) that are in one place
// of the mesh.
struct PhMeshRegion {
  uint32_t place = 0;
  uint32_t subMesh = 0;
  uint32_t firstIndex = 0;
  uint32_t indexCount = 0;
};

// Which triangles of a mesh are to be drawn: all of them, as it is when made,
// or some runs of its indices.
class PhMeshCut {
public:
  struct Run {
    uint32_t subMesh = 0; // PhMesh3d::subMeshes; 0 where there are none
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
  };

  static PhMeshCut nothing() {
    PhMeshCut cut;
    cut._isWhole = false;
    return cut;
  }

  bool isWhole() const { return _isWhole; }
  bool isNothing() const { return !_isWhole && _runs.empty(); }

  // `draw(firstIndex, indexCount)` for what there is of a sub-mesh, which has
  // these in the mesh.
  template <typename Draw>
  void each(size_t subMesh, uint32_t firstIndex, uint32_t indexCount,
            const Draw &draw) const {
    if (_isWhole)
      draw(firstIndex, indexCount);
    else
      for (const Run &run : _runs)
        if (run.subMesh == subMesh)
          draw(run.firstIndex, run.indexCount);
  }

private:
  friend class PhMeshCutter;
  bool _isWhole = true;
  std::vector<Run> _runs;
};

// Where the parts of a large mesh are, to draw only what may be in the picture
// of a tree one stands under. Of runs of its triangles as they are in the mesh,
// which mostly are next to each other: nothing is moved, and what is drawn is
// what was.
class PH_API PhMeshCutter {
public:
  // Null where there is nothing to gain: few triangles, or runs of them that
  // are all over the mesh.
  static std::unique_ptr<const PhMeshCutter> of(const PhMesh3d &mesh);
  // Of one whose triangles are sorted by place, and are of these vertices.
  static std::unique_ptr<const PhMeshCutter>
  ofPlaces(const PhMesh3d &mesh, std::span<const PhMesh3d::Vertex> vertices,
           std::span<const PhMeshRegion> regions);

  // By `transform`, from the mesh's coordinates to the picture's; with
  // `occluders`, without what is behind those.
  PhMeshCut seen(const PhMatrix4f &transform,
                 const PhViewOccluders *occluders = nullptr) const {
    return seen(transform, occluders, {}, 0);
  }
  // Of ofPlaces(), and nothing but the places for which `levels` says `level`.
  PhMeshCut seen(const PhMatrix4f &transform, const PhViewOccluders *occluders,
                 std::span<const uint8_t> levels, uint8_t level) const;
  // Makes the box of each place, by its number, large enough for these.
  void growPlaces(std::vector<PhAABB> &boxes) const;

  size_t bytes() const {
    return _parts.size() * sizeof(Part) + _blocks.size() * sizeof(Block);
  }

private:
  struct Part {
    PhAABB box;
    uint32_t subMesh = 0;
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
  };
  // Some of them that follow each other, all in one place.
  struct Block {
    PhAABB box;
    uint32_t end = 0; // where the next begins
    uint32_t place = 0;
  };
  void add(const PhMeshRegion &region, const PhMesh3d &mesh,
           std::span<const PhMesh3d::Vertex> vertices, uint32_t vertexOffset);

  PhAABB _box;
  std::vector<Part> _parts;
  std::vector<Block> _blocks;
  uint32_t _indexCount = 0;
};