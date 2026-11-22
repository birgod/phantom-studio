#pragma once

#include "core/PhVoxelGrid.hpp"
#include "cv/PhObjects3d.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <unordered_map>
#include <vector>

class PhImage;

// What changed in a place since it was mapped: what is there now that was
// not (added), and what was there that is not (removed). Everything is in the
// map's frame (scene axes, metres); a camera's pose takes its scene axes there.
//
// The reference is drawn as the camera would see it (a depth picture of it,
// each voxel a square as big as it), and what the camera measures is held up
// to that, pixel by pixel. Nearer than the reference is something in front of
// it: added. Farther is the reference seen through: that voxel is removed.
// The same is the reference still there. Where the reference has nothing
// nothing is said -- a place never mapped is not a change. Comparing along
// the camera's rays is what takes care of what hides what: a chair behind a
// table is not removed for being out of sight.
//
// A pixel is held up to the nearest and farthest of the reference around it,
// so a pose a few centimetres off does not make every edge a change; and a
// change counts once it is seen in `confirm` looks, and stops counting once
// it is seen not to be.
//
// A map has holes where it was never seen -- the floor at the feet of a
// camera carried at chest height, a wall low behind a sofa -- and seen from
// elsewhere (a robot's height) such a part is nearer than the reference
// behind it, as a thing brought in would be. So what is found nearer but lies
// on the reference's floor, walls or ceiling (PhRoomPlanes.hpp) is not added.

struct PhMapChangeOptions {
  // The reference's voxel side, metres: how big each of its points is drawn.
  float voxelSize = 0.05f;
  // Nearer or farther than the reference by more than this (metres), plus
  // `marginPerMetre` of the distance, is a change: a depth camera's error
  // grows with distance.
  float margin = 0.08f;
  float marginPerMetre = 0.02f;
  // Every stride-th pixel each way.
  int stride = 2;
  // Readings farther than this are left out (metres; 0: none).
  float farthest = 4.0f;
  // Looks a change must be seen in before it counts.
  int confirm = 4;
  // A thing (added or removed) of fewer voxels than this is noise.
  uint32_t minVoxels = 6;
};

// The reference as the camera would see it: per pixel of a width x height
// picture through `intrinsics`, the depth (along the optical axis; 0 for
// none) and which reference point is there (-1 for none). `mapToCamera` takes
// the map to the camera's scene axes.
struct PhExpectedDepth {
  int width = 0, height = 0;
  std::vector<float> depth;
  std::vector<int32_t> point;
};
PH_API PhExpectedDepth phExpectedDepth(const std::vector<PhVector3f> &reference,
                                       float voxelSize,
                                       const PhMatrix4f &mapToCamera,
                                       const PhCameraIntrinsics &intrinsics);

/**
 * @brief Changes between a reference map and what a camera sees of it now
 *
 * Give it a reference (a map's points, one per voxel), then each depth
 * picture with where the camera was. Not thread safe.
 */
class PH_API PhMapChangeDetector {
public:
  static constexpr int kAdded = 0;
  static constexpr int kRemoved = 1;

  PhMapChangeOptions options;

  // What it is compared with: a map's points, one per voxel. Forgets the
  // changes found against the one before.
  void setReference(std::vector<PhVector3f> points);
  const std::vector<PhVector3f> &reference() const { return _reference; }
  bool hasReference() const { return !_reference.empty(); }
  // The reference made from what the camera sees: each look learn() adds
  // to it, finishLearning() keeps the voxels seen in at least `looks` of
  // them.
  void learn(const PhImage &depth, const PhCameraIntrinsics &intrinsics,
             const PhMatrix4f &cameraToMap);
  void finishLearning(uint32_t looks);
  bool isLearning() const { return _looks > 0; }
  void clear();

  // One look: R32F metres along the optical axis (0 for none), the camera's
  // scene axes to the map.
  void observe(const PhImage &depth, const PhCameraIntrinsics &intrinsics,
               const PhMatrix4f &cameraToMap);

  // The confirmed changes: added voxels' centres, removed reference points.
  std::vector<PhVector3f> added() const;
  std::vector<PhVector3f> removed() const;
  // Them as things, in upright boxes: label kAdded or kRemoved. Biggest
  // first.
  std::vector<PhObject3d> things() const;
  // Rises whenever what is confirmed changes.
  uint64_t version() const { return _version; }

private:
  bool onRoomSurface(const Eigen::Vector3f &p, float margin) const;

  std::vector<PhVector3f> _reference;
  // The reference's floor, walls and ceiling: a plane (normal . p =
  // distance) and around what lies on it.
  struct Surface {
    Eigen::Vector3f normal;
    float distance = 0.0f;
    std::vector<Eigen::Vector3f> outline;
  };
  std::vector<Surface> _surfaces;
  // Per reference point: looks it was seen through, less looks it was seen.
  std::vector<int16_t> _through;
  // Added voxels by key: looks something was there, less looks it was not.
  struct Added {
    PhVector3f centre;
    int16_t score = 0;
  };
  std::unordered_map<uint64_t, Added> _added;
  PhVoxelGrid _learning;
  uint32_t _looks = 0;
  uint64_t _version = 0;
};
