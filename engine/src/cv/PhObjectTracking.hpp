#pragma once

#include "device/range/PhRange.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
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

// ── Legs ─────────────────────────────────────────────────────────────────
// What a depth camera low over the floor -- a small robot's -- sees of a
// person: their legs, two narrow posts that go on up out of the top of the
// view. A box is wider or ends inside the view; a wall is wider still. A
// pole, a chair's or a table's leg looks the same.

struct PhCameraIntrinsics;

// How far inside a depth camera's view a point is, in metres across the view
// at its depth: under the top edge, and in from the nearer side. Negative
// outside. The point is in the camera's scene axes (x right, y up, z
// forward); the lens's distortion is left out.
struct PhViewMargins {
  float top = 0.0f;
  float side = 0.0f;
};
PH_API PhViewMargins phViewMargins(const PhCameraIntrinsics &lens,
                                   const PhVector3f &inCamera);

struct PhLegsOptions {
  // A group is looked at in parts: cells this size, joined where they touch,
  // with at least `fewestPoints` points.
  float cellSize = 0.03f;
  int fewestPoints = 2;
  // A leg is a part at most this wide that goes on up out of the view: its
  // top within `topMargin` of the view's top edge, or of `high`, above which
  // the points were left out.
  float legWidth = 0.25f;
  float topMargin = 0.03f;
  float high = 1.2f;
  // A part this near the view's side may be cut off by it: anything. Nor does
  // going on up out of the view say anything where the view's top is lower
  // than `lowestTop` over the floor -- close by, every box does.
  float sideMargin = 0.02f;
  float lowestTop = 0.32f;
  // A person is a group at most this wide, of one leg or two (`legs`) that
  // hold `legShare` of its points. What is not a leg and not cut off holding
  // more than the rest of its points, it is not a person.
  float personWidth = 0.7f;
  int legs = 2;
  float legShare = 0.8f;
};

// For each of `groups` (phGroupCells of `points`), whether it looks like a
// person's legs: Legs; Not -- wider than a person, or most of it is no leg
// (too wide, or ending inside the view); or Maybe, cut off by the view's side.
// `points` are in the floor's frame, `margins` each one's (phViewMargins).
enum class PhLegsLook : uint8_t { Not, Maybe, Legs };
PH_API std::vector<PhLegsLook> phLooksLikeLegs(
    std::span<const PhVector3f> points, std::span<const PhViewMargins> margins,
    std::span<const PhPointGroup> groups, const PhLegsOptions &options = {});

// A person's two legs a stride apart are two groups, and two things to
// follow that swap and come apart again. Each group that looks like legs is
// joined to the nearest other that looks like legs or may (cut off by the
// view's side), centres within `distance`, the two no wider than
// `personWidth` together: one group, its centre between theirs by their
// points, its corners both's, and Legs. `groups` and `looks` change in place.
PH_API void phPairLegs(std::vector<PhPointGroup> &groups,
                       std::vector<PhLegsLook> &looks, float distance = 0.5f,
                       float personWidth = 0.7f);

// ── Zones ──────────────────────────────────────────────────────────────────
// Parts of the plane (or the floor's space) that mean something: where to look,
// where not to (a door, a moving fan, a plinth), and numbered places a content
// wants told about -- who is in front of which screen, who has stood at the
// counter for three seconds.

class PhImage;

enum class PhZoneShape : uint8_t { Box, Cylinder };
// Include: what is tracked is within one (when there is any); Exclude: what is
// in one is left out. Only Include zones are said to hold an object.
enum class PhZoneUse : uint8_t { Include, Exclude };

struct PhTrackingZone {
  int number = 1;
  PhZoneShape shape = PhZoneShape::Box;
  PhZoneUse use = PhZoneUse::Include;
  // Its middle on the floor, and its bottom: (x, bottom, z).
  PhVector3f position = PhVector3f(0.0f, 0.0f, 0.0f);
  // Degrees about y: 0 has its depth along +z, and yaw turns that towards +x.
  float yaw = 0.0f;
  // Box: across x, up and across z (its own axes).
  PhVector3f size = PhVector3f(2.0f, 2.5f, 2.0f);
  // Cylinder: a ring from innerRadius to radius, height high, from fromAngle to
  // toAngle degrees round (0 along its +z, towards +x; the same at both ends is
  // all the way round). A pillar with a screen round it is a ring.
  float radius = 1.0f;
  float innerRadius = 0.0f;
  float height = 2.5f;
  float fromAngle = 0.0f;
  float toAngle = 0.0f;
  // Seconds in it before an object is dwelling there. 0: never.
  float dwellTime = 0.0f;
  // A picture laid over it (its spot: across, then along, with the picture's
  // top at the far end): only where it is bright holds. A shape drawn by hand.
  std::shared_ptr<const PhImage> mask;
};

// Whether `point` (floor axes) is in `zone`. `withHeight` false asks of the
// plane alone, for a scan across it.
PH_API bool phZoneHolds(const PhTrackingZone &zone, const PhVector3f &point,
                        bool withHeight = true);
// Whether `point` is kept: in no Exclude zone, and in an Include zone if there
// is any.
PH_API bool phZonesKeep(std::span<const PhTrackingZone> zones,
                        const PhVector3f &point, bool withHeight = true);
// Where in `zone` a point is, 0 to 1 each way: a box across its width and its
// depth; a ring round from fromAngle to toAngle, and out from innerRadius to
// radius.
PH_API PhVector2f phZoneSpot(const PhTrackingZone &zone,
                             const PhVector3f &point);
// A zone's corners on the plane, for drawing it.
PH_API std::vector<PhVector2f> phZoneOutline(const PhTrackingZone &zone);

// Says which Include zone each object is in (where it stands on the plane, the
// first zone in the list that holds it) and how long it has been there. Kept by
// id from one update to the next. Not thread safe.
class PH_API PhZoneDwell {
public:
  void update(std::vector<PhTrackedObject> &objects,
              std::span<const PhTrackingZone> zones, float dt);
  void reset() { _in.clear(); }

private:
  struct In {
    int zone = 0;
    float dwell = 0.0f;
  };
  std::unordered_map<int, In> _in;
};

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
  // How fast something new may already be going: the spread of its first
  // speed (metres a second; pixels a second for boxes from a picture).
  float fastestSpeed = 2.0f;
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
