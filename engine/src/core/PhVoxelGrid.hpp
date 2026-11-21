#pragma once

#include "core/PhColor.hpp"
#include "core/PhPointCloud.hpp"
#include "math/PhAABB.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <unordered_map>
#include <vector>

// Which point stands for a voxel: the mean of the points that fell in it (the
// shape kept to within a voxel), or its centre (a regular grid, what a voxel
// drawn as a cube sits on).
enum class PhVoxelPoint : uint8_t { Centroid, Centre };

// Space cut into cubes of one size, keeping only the ones points fell in:
// how many, where on average and what colour on average. Voxel (i, j, k)
// spans [i, i + 1) * size on x and so on, so grids of one size line up
// wherever their points came from.
class PH_API PhVoxelGrid {
public:
  struct Voxel {
    PhVector3i index = PhVector3i::Zero();
    uint32_t count = 0;
    PhVector3f centroid = PhVector3f::Zero();
    PhColor color = PhColor::White;
    // What it is, by the votes it was given (vote()); -1 for nothing named.
    int label = -1;
  };

  explicit PhVoxelGrid(float voxelSize = 0.05f);

  float voxelSize() const { return _size; }
  // Empties the grid: what is in it was counted in the old size.
  void setVoxelSize(float metres);

  void clear();
  size_t size() const { return _voxels.size(); }
  bool empty() const { return _voxels.empty(); }

  void insert(const PhVector3f &point, const PhColor &color = PhColor::White);
  // Every point of `cloud`, carried into the grid's space by `cloudToGrid`.
  void insert(const PhPointCloud &cloud,
              const PhMatrix4f &cloudToGrid = PhMatrix4f::Identity());

  // A vote for what the voxel holding `point` is: a class's index, or -1 for
  // nothing anyone named; less than -1 is no vote. A voxel no point fell in
  // takes none. Its label is
  // the one a majority of its votes say, while one does (Boyer-Moore: a
  // running count, no tally of every class): a chair seen as a chair from
  // most places stays one where a few looks missed it.
  void vote(const PhVector3f &point, int label);
  // Each point of `cloud` voting `labels` (one each), carried as insert().
  void vote(const PhPointCloud &cloud, const std::vector<int16_t> &labels,
            const PhMatrix4f &cloudToGrid = PhMatrix4f::Identity());
  int labelAt(const PhVector3i &index) const;

  PhVector3i indexOf(const PhVector3f &point) const;
  PhVector3f centreOf(const PhVector3i &index) const;
  // How many points fell in that voxel; 0 for one nothing did.
  uint32_t countAt(const PhVector3i &index) const;

  // The voxels holding at least `minPoints`, ordered by index (z, then y,
  // then x) so the same points give the same list.
  std::vector<Voxel> voxels(uint32_t minPoints = 1) const;
  // One point per voxel holding at least `minPoints`, coloured by its mean;
  // intensity is how many points it holds.
  PhPointCloud toPointCloud(PhVoxelPoint point = PhVoxelPoint::Centroid,
                            uint32_t minPoints = 1) const;
  // Around every voxel's cube.
  PhAABB bounds() const;

private:
  struct Sum {
    uint32_t count = 0;
    double x = 0, y = 0, z = 0;
    uint64_t r = 0, g = 0, b = 0, a = 0;
    int16_t label = -1;
    uint16_t votes = 0;
  };
  float _size;
  std::unordered_map<uint64_t, Sum> _voxels;
};

// `cloud` thinned to one point per voxel of `voxelSize` metres -- each the
// mean of its points, coloured by their mean -- keeping its time, frame and
// sensor pose.
PH_API PhPointCloud phVoxelDownsample(
    const PhPointCloud &cloud, float voxelSize,
    PhVoxelPoint point = PhVoxelPoint::Centroid, uint32_t minPoints = 1);
