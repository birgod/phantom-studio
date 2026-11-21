#pragma once

#include "core/PhMesh3d.hpp"
#include "core/PhPointCloud.hpp"
#include "core/PhTsdfVolume.hpp"
#include "core/PhVoxelGrid.hpp"
#include "cv/PhSlam.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <map>
#include <vector>

// How a SLAM's map is made (PhSlamMap).
struct PhSlamMapOptions {
  // The side of a voxel, in metres.
  float resolution = 0.05f;
  // Readings further than this are left out: a depth camera's error grows
  // with distance, and far walls smear the map.
  float maxDepth = 4.0f;
  // Every stride-th depth pixel each way.
  int stride = 2;
  // Voxels seen from fewer keyframes than this are left out of points():
  // each keyframe counts once in a voxel, so 2 drops what one glance alone
  // made up.
  uint32_t minPoints = 1;
  // Also a surface (surface()): each keyframe's points along their rays into
  // a TSDF of the map's voxels. Several times the work of the points alone.
  bool surface = false;
};

// The map a SLAM builds, made by the engine from the provider's keyframes:
// each keyframe's points (its depth, in the camera's scene axes, thinned to
// the map's voxels) go in through the keyframe's pose. When the provider
// moves keyframes (a loop closed), the map is made again from them, so
// whatever drifted lines up again.
class PH_API PhSlamMap {
public:
  explicit PhSlamMap(const PhSlamMapOptions &options = {});

  // Made again from the points the keyframes kept: a coarser resolution holds
  // up, a finer one cannot bring back what was thinned away. The depth
  // cut and stride apply to keyframes from then on.
  void setOptions(const PhSlamMapOptions &options);
  const PhSlamMapOptions &options() const { return _options; }

  void addKeyframe(int64_t id, const PhSlamFrame &frame,
                   const PhMatrix4f &pose);
  // New poses for keyframes already added (unknown ids are ignored); the map
  // is made again from all of them.
  void updatePoses(const std::vector<PhSlamKeyframe> &keyframes);
  void clear();

  size_t keyframeCount() const { return _keyframes.size(); }
  bool hasKeyframe(int64_t id) const { return _keyframes.contains(id); }
  // Rises with every change to the map.
  uint64_t version() const { return _version; }
  const PhVoxelGrid &grid() const { return _grid; }
  // The map as one point per voxel.
  PhPointCloud points(PhVoxelPoint point = PhVoxelPoint::Centroid) const;
  // Where the keyframes were taken, oldest first.
  std::vector<PhVector3f> path() const;
  // The map's surface, facing where the camera went; empty without
  // options().surface. Made now from what is in the volume: a fraction of a
  // second for a room.
  PhMesh3d surface() const;

private:
  struct Keyframe {
    // Its points in the camera's scene axes, thinned to the map's voxels.
    PhPointCloud points;
    PhMatrix4f pose;
    int64_t timeNs = 0;
  };
  // Kept for making the map again; ordered by id, which is taken order. Only
  // the thinned points: a keyframe's pictures would be megabytes each.
  std::map<int64_t, Keyframe> _keyframes;
  PhSlamMapOptions _options;
  PhVoxelGrid _grid;
  PhTsdfVolume _tsdf;
  uint64_t _version = 0;

  PhPointCloud pointsOf(const PhSlamFrame &frame) const;
  void rebuild();
};
