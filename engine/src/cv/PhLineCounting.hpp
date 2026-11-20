#pragma once

#include "cv/PhDetectionTracking.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

// Counting the tracks (PhDetectionTracker's) that cross a line in the picture:
// a gate's way in and way out. Pixels, y down.
//
// Each track is one point -- across its box at its middle, down it at
// `anchor` (1: its bottom, where it meets the road) -- and is on one side of
// the line or the other only once it is more than `margin` pixels from it, so
// a car standing on the line does not count again and again. Crossing from the
// line's left to its right, looking from its start to its end, is forward; the
// other way, backward. Only a crossing between the line's ends counts, and
// only by a track given at least `minHits` detections.
//
// What a track is comes from everything it was found as, each detection
// weighted by its score. `classes` lists what counts in groups: "car/truck/
// bus, motorcycle" is two, a vehicle on four wheels (which a detector takes
// for one class or another of the three by turns) and a motorcycle. A track
// counts when one group holds at least `minShare` of what it was found as --
// a boat trailer, found as a car, a boat, a plane or a motorcycle by turns,
// does not -- and as the class of that group it was found as most. What does
// not count is tallied all the same, as what it was most found as.

struct PhLineCounterOptions {
  PhVector2f start = PhVector2f(0.0f, 240.0f);
  PhVector2f end = PhVector2f(640.0f, 240.0f);
  float anchor = 1.0f;
  float margin = 10.0f;
  int minHits = 3;
  float minShare = 0.5f;
  // Groups of class names, comma-separated, a group's joined by '/'; empty
  // counts all.
  std::string classes = "car/truck/bus, motorcycle";
  // The detector's class names, by index (PhClassNames); empty for COCO's.
  std::vector<std::string> names;
};

struct PhLineCrossing {
  int id = 0;
  // The class it crossed as (COCO's index).
  int label = 0;
  bool forward = true;
  // Whether it is one of the classes counted: those that are not are only
  // tallied.
  bool counts = true;
};

/**
 * @brief Counts what crosses a line, each way, by class
 *
 * Not thread safe: one stream, one thread.
 */
class PH_API PhLineCounter {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhLineCounter(
      const PhLineCounterOptions &options = PhLineCounterOptions());
  ~PhLineCounter();

  PhLineCounter(const PhLineCounter &) = delete;
  PhLineCounter &operator=(const PhLineCounter &) = delete;

  const PhLineCounterOptions &options() const;
  // Takes effect from the next update; the tracks' sides are kept.
  void setOptions(const PhLineCounterOptions &options);

  // The tracks of one picture (all of them: one missing is gone). Returns
  // what crossed in it, counted or not.
  const std::vector<PhLineCrossing> &
  update(std::span<const PhTrackedDetection> tracks);

  int forwardCount() const;
  int backwardCount() const;
  // Every class's crossings, counted or not: label -> (forward, backward).
  const std::map<int, std::pair<int, int>> &tally() const;

  // The counts start over; where each track is stays known.
  void resetCounts();
  // Everything, as new.
  void reset();

  // How far right of the line `p` is (pixels), and how far along it (0 at
  // its start, 1 at its end); along is -1 for a line of no length.
  static std::pair<float, float> place(const PhVector2f &start,
                                       const PhVector2f &end,
                                       const PhVector2f &p);
};

// "car/truck/bus, motorcycle" -> {{car, truck, bus}, {motorcycle}}, lower case.
PH_API std::vector<std::vector<std::string>>
phClassGroups(const std::string &classes);
