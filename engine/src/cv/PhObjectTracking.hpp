#pragma once

#include "PhApi.hpp"
#include "PhRange.hpp"
#include "PhTrackedObjects.hpp"
#include "PhVector.hpp"
#include <span>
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
};

// Points joined by steps of no more than `distance` (DBSCAN), where each group
// has at least `fewest` points within `distance` of one of its own. The rest is
// noise.
PH_API std::vector<PhPointGroup>
phGroupPoints(std::span<const PhVector2f> points, float distance, int fewest);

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
    float age = 0.0f;
    float seenFor = 0.0f; // while not confirmed
    float missing = 0.0f; // seconds since last seen
    float stillFor = 0.0f;
    int sightings = 0;
  };

  void predict(Track &track, float dt) const;
  void correct(Track &track, const PhPointGroup &group) const;
  void match(std::vector<Track *> &tracks, std::span<const PhPointGroup> groups,
             std::vector<char> &taken, std::vector<char> &matched) const;

  std::vector<Track> _tracks;
  std::vector<PhTrackedObject> _published;
  int _nextId = 1;
};
