#pragma once

#include "core/PhMesh3d.hpp"
#include "core/PhPointCloud.hpp"
#include "core/PhTsdfVolume.hpp"
#include "core/PhVoxelGrid.hpp"
#include "cv/PhObjects3d.hpp"
#include "cv/PhSlam.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

struct PhSegmentation;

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

  // What a keyframe's picture showed (a segmentation of its colour, through
  // `intrinsics`): each of its points takes the class of the pixel it falls
  // on, and votes so in the map's voxels (PhVoxelGrid::vote). A keyframe is
  // labelled once; one not added (or gone) is ignored.
  void labelKeyframe(int64_t id, const PhSegmentation &segmentation,
                     const PhCameraIntrinsics &intrinsics);
  bool isLabelled(int64_t id) const;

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
  // The map's voxels coloured by what they are (phObjectLabelColour of the
  // class's name in `names`, PhClassNames; dark grey for nothing named);
  // intensity is the class, -1 for none.
  PhPointCloud classPoints(const std::vector<std::string> &names = {}) const;
  // The things in the map: the voxels of one class that touch, each a thing
  // of at least `minVoxels` and `smallest` metres across one way at least,
  // in an upright box (the map's y is up). Biggest first.
  std::vector<PhObject3d> things(uint32_t minVoxels = 8,
                                 float smallest = 0.1f) const;

private:
  struct Keyframe {
    // Its points in the camera's scene axes, thinned to the map's voxels.
    PhPointCloud points;
    PhMatrix4f pose;
    int64_t timeNs = 0;
    // Each point's class (-1 none, -2 no vote: on a segment's edge) once
    // labelled; empty before.
    std::vector<int16_t> labels;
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
