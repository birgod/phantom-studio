#pragma once

#include "core/PhPointCloud.hpp"
#include "cv/PhPointCloudRegistration.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <optional>
#include <stop_token>
#include <string>
#include <vector>

// Where a map saved on another day lies in today's map, kept up as today's
// grows. Both are a SLAM's maps (points, one per voxel, metres, y up), and
// neither is quite rigid: a SLAM drifts, so a room mapped twice comes out
// bent a little differently each time, and no one turn and shift lays the
// whole of one on the other. Near the camera one does: so only today's map
// around the camera is aligned, and as the camera moves the alignment is
// drawn along from where it was (ICP), which follows the bend.
//
// Found first from nothing (PhPointCloudRegistration.hpp) at three and five
// times the voxel -- a thinned map is too thin to tell a place by at its own
// voxel, and one scale alone often finds the room's symmetry -- and kept only
// when the two agree. Lost (drawn along and failing a few times in a row: the
// camera somewhere the saved map never was), it is found again.

struct PhMapAlignOptions {
  // The maps' voxel side, metres.
  float voxelSize = 0.05f;
  // Metres around the camera (across the floor) of today's map that are
  // aligned; 0 aligns the whole of both.
  float radius = 4.0f;
  // Both maps have y up (a SLAM with an IMU): only a turn about y.
  bool upright = true;
  // A registration provider's way; empty is the first.
  std::string method;
};

class PH_API PhMapAligner {
public:
  PhMapAlignOptions options;

  // The saved map. Forgets where it was.
  void setReference(std::vector<PhVector3f> points);
  bool hasReference() const { return !_reference.empty(); }
  void clear();

  // One go: today's map and, if known, where the camera is in it. Finds the
  // reference, or draws the alignment along; takes a fraction of a second to
  // a second, so is meant for a thread of its own. False with `error` when
  // there is no way of aligning; true otherwise, found or not.
  bool step(const std::vector<PhVector3f> &today,
            const std::optional<PhVector3f> &cameraAt, std::stop_token stop,
            std::string &error);

  // Today's map -> the reference, once found.
  const std::optional<PhRegistration> &alignment() const { return _kept; }
  // Whether the next step searches from nothing (not found yet, or lost).
  bool searching() const { return !_kept || _misses >= kLostAfter; }
  // Steps that drew the alignment along / found it from nothing, so far.
  int follows() const { return _follows; }
  int finds() const { return _finds; }

  static constexpr int kLostAfter = 5;

private:
  std::vector<PhVector3f> _reference;
  std::optional<PhRegistration> _kept;
  int _misses = 0;
  int _follows = 0;
  int _finds = 0;
};

// The points within `radius` of `at` across the floor (x and z); all of
// them for a radius of 0.
PH_API std::vector<PhVector3f>
phPointsAround(const std::vector<PhVector3f> &points, const PhVector3f &at,
               float radius);
