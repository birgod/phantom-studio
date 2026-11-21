#pragma once

#include "calibration/PhCalibrationSolve.hpp"
#include "core/PhColor.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhPointCloud.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <vector>

// A room's shape as its flat parts: the floor, the walls, the ceiling, a
// table top -- what a map is mostly made of, and all a planner, a projection
// or a game needs of it. Found in a map's points (a SLAM's Map), in a scene's
// axes with y up.
struct PhRoomPlane {
  enum class Kind : uint8_t { Floor, Ceiling, Wall, Other };
  Kind kind = Kind::Other;
  // Facing into the room: the floor's up, a wall's towards where the camera
  // went.
  PhPlane plane;
  size_t points = 0;
  // Around what lies on it, on the plane: the corners of its convex hull,
  // wound so that (b - a) x (c - a) is the plane's normal.
  std::vector<PhVector3f> outline;
  // Its points' mean colour.
  PhColor color = PhColor::White;
};

struct PhRoomPlaneOptions {
  // How far from a plane a point may lie and still be on it, in metres.
  float tolerance = 0.04f;
  // A plane needs at least this many points (of a map's one per voxel) to
  // count: with 5 cm voxels, 200 is half a square metre.
  size_t minPoints = 200;
  int maxPlanes = 16;
  // Within this many degrees of level is a floor or ceiling, of upright a
  // wall; between is Other.
  float levelDegrees = 15.0f;
  // Points of one plane further apart than this, along it, are two planes:
  // the same wall line in two rooms, a floor seen through a door.
  float gap = 0.25f;
};

// The biggest flat parts of `points`, biggest first; `inside` is a point in
// the room (where the camera went), which says which way they face. The
// biggest level one facing up is the Floor, and any other at its height; the
// Ceiling likewise facing down; other level ones (a table, a shelf) are
// Other.
PH_API std::vector<PhRoomPlane>
phFindRoomPlanes(const PhPointCloud &points, const PhVector3f &inside,
                 const PhRoomPlaneOptions &options = {});

// Each plane's outline as triangles, facing into the room, in its colour.
PH_API PhMesh3d phRoomPlanesMesh(const std::vector<PhRoomPlane> &planes);
