#pragma once

#include "PhApi.hpp"
#include "PhMatrix.hpp"
#include "PhRange.hpp"
#include "PhTrackedObjects.hpp"
#include "PhVector.hpp"
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

// From what scanners return to things with an id: place the returns on a plane,
// group them, and follow the groups. No device or asset in here, so all of it
// can be checked against a world made up for the purpose. Points on the plane
// are (x, z) in metres, scene axes.

// Where a scanner stands on the plane: as a node at (x, 0, z), turned `yaw`
// degrees about y, would be. `flipped` is one mounted upside down, whose scan
// runs the other way round.
struct PhScanPlacement {
  float x = 0.0f;
  float z = 0.0f;
  float yaw = 0.0f;
  bool flipped = false;
};

// A scan's returns on the plane. `background`, if not empty, has for each beam
// the range to what is always there: a return no nearer than that less `margin`
// is left out (and `droppedInto`, if given, gets it).
PH_API void phPlaceScan(const PhLaserScanFrame &scan,
                        const PhScanPlacement &placement,
                        std::span<const float> background, float margin,
                        std::vector<PhVector2f> &into,
                        std::vector<PhVector2f> *droppedInto = nullptr);

// A background from scans of the empty room: for each beam, the nearest
// anything came on it or the beams beside it, whose returns jump along the edge
// of things. 0 where no return ever came. Scans of another length are ignored.
PH_API std::vector<float>
phLearnScanBackground(std::span<const std::vector<float>> scans);

struct PhPointGroup {
  PhVector2f centre = PhVector2f(0.0f, 0.0f);
  PhVector2f min = PhVector2f(0.0f, 0.0f);
  PhVector2f max = PhVector2f(0.0f, 0.0f);
  int points = 0;
  float height = 0.0f; // metres from the plane to its top; 0 from a 2D scan
};

// Points joined by steps of no more than `distance` (DBSCAN), where each group
// has at least `fewest` points within `distance` of one of its own. The rest is
// noise.
PH_API std::vector<PhPointGroup>
phGroupPoints(std::span<const PhVector2f> points, float distance, int fewest);

// ── Point clouds over a floor ──────────────────────────────────────────────
// A depth camera or a 3D LiDAR looking at a floor (or a table): what stands on
// it, from above. The floor's frame is the scene's (x right, y up, z forward)
// with the floor at y = 0, so (x, z) is the plane the scanners above work on.

// Where a sensor is over the floor: as a node at (x, height, z) turned `yaw`
// degrees about y (0 looks along +z, and yaw turns it towards +x), pitched
// `tilt` degrees down and rolled `roll` degrees about where it looks, its right
// side up.
struct PhFloorPlacement {
  float x = 0.0f;
  float height = 1.0f;
  float z = 0.0f;
  float yaw = 0.0f;
  float tilt = 0.0f;
  float roll = 0.0f;
};

// Takes a point in a device's frame (optical: x right, y down, z forward) to
// the floor's.
PH_API PhMatrix4f phFloorFromDevice(const PhFloorPlacement &placement);

// The largest flat surface among `points` (in the device's frame), taken for
// the floor: how high the device is over it and how it is tilted and rolled.
// x, z and yaw are `given`'s -- a floor says nothing about them.
struct PhFloorFit {
  bool found = false;
  PhFloorPlacement placement;
  size_t inliers = 0;
  double rms = 0.0; // metres
};
PH_API PhFloorFit phFindFloor(std::span<const PhVector3f> points,
                              const PhFloorPlacement &given,
                              float tolerance = 0.02f);

// The floor in square cells, with what came down in each: how many points, the
// highest of them, and where they were across the floor.
class PH_API PhFloorGrid {
public:
  struct Cell {
    int x = 0;
    int z = 0;
    int points = 0;
    float top = 0.0f;
    float sumX = 0.0f;
    float sumZ = 0.0f;
    PhVector2f min = PhVector2f(0.0f, 0.0f);
    PhVector2f max = PhVector2f(0.0f, 0.0f);
  };

  explicit PhFloorGrid(float cellSize = 0.03f);

  float cellSize() const { return _cellSize; }
  int cellOf(float metres) const;
  static int64_t key(int x, int z);

  void clear();
  // A point in the floor's frame.
  void add(const PhVector3f &point);

  const Cell *find(int x, int z) const;
  const std::unordered_map<int64_t, Cell> &cells() const { return _cells; }

private:
  float _cellSize;
  std::unordered_map<int64_t, Cell> _cells;
};

// What is always there, as the height of its top in each cell -- furniture,
// the edge of a table. Learned from grids of the empty floor: for each cell the
// highest anything came there or in the cells beside it, whose tops jump along
// the edges of things.
class PH_API PhFloorBackground {
public:
  void clear();
  bool empty() const { return _tops.empty(); }
  void learn(std::span<const PhFloorGrid> grids);
  // Whether a point is the background, or within `margin` metres above it.
  bool covers(const PhVector3f &point, float margin) const;
  float cellSize() const { return _cellSize; }

  // To keep with an asset: the cell size, then each cell as x, z and its top.
  std::vector<float> save() const;
  void load(std::span<const float> saved);

private:
  float _cellSize = 0.0f;
  std::unordered_map<int64_t, float> _tops;
};

// Cells with at least `fewest` points in, joined where their centres are no
// more than `distance` metres apart: a group's corners are those of its points
// and its height the highest of them. Its centre is the middle of the floor it
// covers, each cell counted once: seen from the side as well as from above, the
// near face of a thing piles its points into the few cells along its front,
// and a mean of the points would put it there. Each cell's group, if
// `groupOfCell` is given (none when it had too few).
PH_API std::vector<PhPointGroup>
phGroupCells(const PhFloorGrid &grid, float distance, int fewest,
             std::unordered_map<int64_t, int> *groupOfCell = nullptr);

struct PhObjectTrackerOptions {
  // Metres from where something was expected that a group can still be it.
  float trackDistance = 0.6f;
  // Seconds a new group has to go on being there before it counts.
  float appearTime = 0.2f;
  // Seconds something goes on being followed with nothing seen of it.
  float lostTime = 0.7f;
  // Metres a second below which something is not moving.
  float stopSpeed = 0.15f;
  float settleTime = 0.5f;
  float stopTime = 2.0f;
  // How much positions are trusted (metres), and how suddenly things are
  // expected to change speed (metres a second a second). A larger first or
  // smaller second is steadier and slower to follow.
  float measurementNoise = 0.05f;
  float manoeuvre = 3.0f;
};

// Follows groups from one moment to the next. Not thread safe: one stream, one
// thread.
class PH_API PhObjectTracker {
public:
  PhObjectTrackerOptions options;

  // What was found now, `dt` seconds after the last time. Returns the objects
  // that count, ordered by id.
  const std::vector<PhTrackedObject> &
  update(std::span<const PhPointGroup> groups, float dt);
  const std::vector<PhTrackedObject> &objects() const { return _published; }
  // For each group of the last update, the id of what took it -- 0 for none.
  // Something not yet counted has an id already; it is not among objects().
  const std::vector<int> &groupIds() const { return _groupIds; }
  void reset();

private:
  struct Axis {
    float position = 0.0f;
    float velocity = 0.0f;
    float p00 = 0.0f;
    float p01 = 0.0f;
    float p11 = 0.0f;
  };
  struct Track {
    int id = 0;
    bool confirmed = false;
    Axis x;
    Axis z;
    float width = 0.0f;
    float depth = 0.0f;
    float height = 0.0f;
    float age = 0.0f;
    float seenFor = 0.0f; // while not confirmed
    float missing = 0.0f; // seconds since last seen
    float stillFor = 0.0f;
    int sightings = 0;
  };

  void predict(Track &track, float dt) const;
  void correct(Track &track, const PhPointGroup &group) const;
  void match(std::vector<Track *> &tracks, std::span<const PhPointGroup> groups,
             std::vector<char> &taken, std::vector<char> &matched);

  std::vector<Track> _tracks;
  std::vector<PhTrackedObject> _published;
  std::vector<int> _groupIds;
  int _nextId = 1;
};
