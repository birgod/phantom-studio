#pragma once

#include "math/PhAABB.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

class PhMesh3d;
class PhViewOccluders;

// Which triangles of a mesh are to be drawn: all of them, as it is when made,
// or some runs of its indices.
class PhMeshCut {
public:
  struct Run {
    uint32_t subMesh = 0; // PhMesh3d::subMeshes; 0 where there are none
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
  };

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

  // By `transform`, from the mesh's coordinates to the picture's; with
  // `occluders`, without what is behind those.
  PhMeshCut seen(const PhMatrix4f &transform,
                 const PhViewOccluders *occluders = nullptr) const;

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
  // Some of them that follow each other.
  struct Block {
    PhAABB box;
    uint32_t end = 0; // where the next begins
  };
  PhAABB _box;
  std::vector<Part> _parts;
  std::vector<Block> _blocks;
  uint32_t _indexCount = 0;
};