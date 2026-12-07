#pragma once

#include "core/PhVoxelGrid.hpp"
#include "device/sensor/PhSensors.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

// Where a robot on the floor can go: the floor cut into square cells, each
// free, occupied or not known -- what a path planner reads, as ROS's
// nav_msgs/OccupancyGrid has it (-1 unknown, 0 free, 100 occupied).
//
// Made from a map's voxels seen from above, a column of them per cell: one
// with something between `obstacleLow` and `obstacleHigh` over the floor
// there (what the robot would hit) is occupied; one that has only floor is
// free; one with neither was not seen and is unknown. Floor that was never seen
// stays unknown, so a planner keeps off it; something that was there and went
// stays occupied (nothing is cleared).
//
// Axes: the scene's floor -- cell (i, j) is x from originX + i * cellSize and
// z from originZ + j * cellSize; the map's floor is at floorY, each cell's
// own near it.
struct PhOccupancyGridFrame {
  static constexpr const char *kKind = "OccupancyGrid";
  PhSensorStamp stamp;
  int width = 0;  // cells along x
  int height = 0; // cells along z
  float cellSize = 0.05f;
  float originX = 0.0f;
  float originZ = 0.0f;
  float floorY = 0.0f;
  // Row by row (z), -1 / 0 / 100.
  std::vector<int8_t> cells;

  int8_t at(int i, int j) const {
    return cells[static_cast<size_t>(j) * width + i];
  }
};

// Seen from above: occupied black, free white, unknown transparent; up the
// picture is +z.
PH_API std::shared_ptr<const PhImage>
phSensorPicture(const PhOccupancyGridFrame &frame,
                const PhSensorViewParams &params);
// A point on the floor per cell that is known: free pale, occupied red.
PH_API std::shared_ptr<PhPointCloud>
phSensorPoints(const PhOccupancyGridFrame &frame,
               const PhSensorViewParams &params);

using PhOccupancyGridSensor = PhSensorOf<PhOccupancyGridFrame>;

struct PhOccupancyOptions {
  // Over the floor, in metres: what is between these is in the way. Below
  // is the floor's own roughness (a rug, a threshold), above is what the
  // robot passes under.
  float obstacleLow = 0.08f;
  float obstacleHigh = 1.0f;
  // How far from the floor a voxel still counts as floor.
  float floorTolerance = 0.06f;
  // The floor is taken where it is, not as one height: a column's lowest
  // voxel within this of the map's floor is that column's floor, and a column
  // with none takes the floor of the nearest that has one, as far as
  // `floorReach` away. A map drifts (a degree tilts the floor 5 cm in 3 m) and
  // floors are not flat; measured from one height, the far floor would be in
  // the way.
  float floorSearch = 0.3f;
  float floorReach = 0.5f;
  // Where the floor is; empty finds it (phFindFloorHeight), under
  // `cameraY` when that is known.
  std::optional<float> floorY;
  std::optional<float> cameraY;
};

// The floor's height in a map whose y is up. Given where the camera was
// carried (`cameraY`, a robot's camera rides at one height over the floor),
// the busiest layer of voxels from 10 cm to 2 m under it; else the lowest
// layer holding a good share of what the busiest holds -- under the walls'
// and furniture's, but a map that drifted down at one end has layers lower
// than its floor. Empty for a map with no such layer.
PH_API std::optional<float>
phFindFloorHeight(const PhVoxelGrid &grid,
                  std::optional<float> cameraY = std::nullopt);

// `grid` seen from above, its cells the voxels' size. Empty (no cells) when
// the floor is not known and cannot be found.
PH_API PhOccupancyGridFrame phOccupancyGrid(const PhVoxelGrid &grid,
                                            const PhOccupancyOptions &options);

// The room a robot has on the grid's floor: how far its footprint -- a
// `length` (along `forward`) by `width` rectangle about `at` -- goes each way
// before it reaches an occupied cell, up to `range`. `at` and `forward` are
// on the floor (the scene's x and z; `forward` need not be unit length).
// Ahead and behind look along the footprint's width, left and right along its
// length; `nearest` is the closest occupied cell in any direction from the
// footprint's edge. Cells are squares: a cell's edge counts, not its centre.
// `turn` is the room for turning on the spot: from the circle the footprint
// sweeps turning about `at` (its corners' circle) to the nearest occupied
// cell, 0 when one is in it.
// A cell already inside the footprint (`inside`: a map that drifted, or
// something that touches the robot) is not in any one direction. Unknown
// cells are in the way when `unknownBlocks`; past the grid's edges nothing is.
struct PhClearance {
  float ahead = 0.0f;
  float behind = 0.0f;
  float left = 0.0f;
  float right = 0.0f;
  float nearest = 0.0f;
  float turn = 0.0f;
  int inside = 0;
};

PH_API PhClearance phClearance(const PhOccupancyGridFrame &grid,
                               const PhVector2f &at, const PhVector2f &forward,
                               float length, float width, float range,
                               bool unknownBlocks = false);

// What a depth camera sees now, laid over a map's grid: a cell where `points`
// (in the map's axes, y up) show something between `obstacleLow` and
// `obstacleHigh` over the grid's floor becomes occupied; one where they show
// only floor (within `floorTolerance` of it) becomes free -- whatever the map
// had. Cells not seen, and what is above or below those heights, keep the
// map's value. A map is rebuilt from keyframes now and then and never clears
// what went away: this is how a robot sees the person who just stepped in
// front of it, and the floor where they no longer are. One floor height is
// taken: `floorY` when given (phFloorFromPoints, the floor the camera sees
// now), else the grid's. Use it near the robot, where a map's tilt does not
// yet lift the floor into the way. Points past the grid's edges are dropped.
struct PhLiveCells {
  int occupied = 0; // cells seen in the way now that the map had not
  int freed = 0;    // cells the map had in the way, seen free now
};

PH_API PhLiveCells phOverlayPoints(PhOccupancyGridFrame &grid,
                                   std::span<const PhVector3f> points,
                                   const PhOccupancyOptions &options,
                                   std::optional<float> floorY = std::nullopt);

// The same, remembered: what a depth camera has seen of each cell lately,
// laid over a map's grid. A camera looking down at the floor ahead does not
// see the last few decimetres in front of the robot; walking on, the cells
// there were last seen a moment ago, and that is what counts -- not the map's
// keyframes of someone who has since gone. The last sight of a cell wins;
// sights older than what overlay() is asked for are left out. Cells are on
// the lattice of `cellSize` from the map's origin, so a grid that grows keeps
// them.
class PH_API PhLiveOccupancy {
public:
  // What `points` show at `timeNs`, judged as phOverlayPoints does over a
  // floor at `floorY`. A new cellSize forgets what was seen before.
  void add(std::span<const PhVector3f> points, float floorY, float cellSize,
           const PhOccupancyOptions &options, int64_t timeNs);
  // What was seen at `sinceNs` or later, over `grid` (cells past its edges
  // left out); the cells it changed.
  PhLiveCells overlay(PhOccupancyGridFrame &grid, int64_t sinceNs) const;
  // Drops what was seen before `beforeNs`.
  void forget(int64_t beforeNs);
  void clear();
  size_t size() const { return _cells.size(); }

private:
  struct Seen {
    bool inTheWay = false;
    int64_t timeNs = 0;
  };
  float _cellSize = 0.0f;
  std::unordered_map<int64_t, Seen> _cells;
};

// The floor's height under `points` (y up), as a depth camera looking down
// sees it: the height most of them share, to the centimetre, within `search`
// of `near` (a map's floor). A map finds its floor from voxels a few
// centimetres tall, and a few centimetres off is enough to put the floor
// itself in the way of an obstacleLow of 4 cm. Empty when less than
// `minShare` of the points are on one height there (a wall filling the
// view).
PH_API std::optional<float>
phFloorFromPoints(std::span<const PhVector3f> points, float near,
                  float search = 0.08f, float minShare = 0.1f);
