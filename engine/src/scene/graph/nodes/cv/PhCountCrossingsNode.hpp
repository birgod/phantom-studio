#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <map>
#include <memory>
#include <string>
#include <utility>

// Counts the tracks (Track Detections' rows) that cross a line in the picture:
// a gate's way in and way out. Each track is one point -- across its box at
// its middle, down it at `anchor` (1: its bottom, where it meets the road) --
// and is on one side of the line or the other only once it is more than
// `margin` pixels from it, so a car standing on the line does not count again
// and again. Crossing from the line's left to its right, looking from its
// start to its end, is forward; the other way, backward. Only a crossing
// between the line's ends counts.
//
// What a track is comes from everything it was found as, each detection
// weighted by its score. `classes` lists what counts in groups: "car/truck/
// bus, motorcycle" is two, a vehicle on four wheels (which a detector takes
// for one class or another of the three by turns) and a motorcycle. A track
// counts when one group holds at least `minShare` of what it was found as --
// a boat trailer, found as a car, a boat, a plane or a motorcycle by turns,
// does not -- and as the class of that group it was found as most, so one
// picture taking a van for a truck does not count a truck. Only tracks given
// at least `minHits` detections count. What does not count is tallied all
// the same, as what it was most found as, for the summary.
//
// Wire Track Detections' `stepped` to `step` and its `tracks` to `tracks`.
// For a model of classes of its own, wire Detect Objects' `names` to `names`:
// `classes` and what is said are then in its names (PhClassNames), not COCO's.
// Each crossing pulses `forward` or `backward` with `id`, `label` (the class's
// name) and `event` (forwardName or backwardName) -- one a step, the rest the
// steps after. `image` draws the line on a picture.
class PH_API PhCountCrossingsNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCountCrossingsNode();
  ~PhCountCrossingsNode() override;

  PhVector2f getLineStart() const;
  void setLineStart(const PhVector2f &point);
  PhVector2f getLineEnd() const;
  void setLineEnd(const PhVector2f &point);
  float getAnchor() const;
  void setAnchor(float anchor);
  float getMargin() const;
  void setMargin(float pixels);
  int getMinHits() const;
  void setMinHits(int hits);
  float getMinShare() const;
  void setMinShare(float share);
  // Groups of class names that count, comma-separated, the classes of a group
  // joined by '/'; empty counts all.
  const std::string &getClasses() const;
  void setClasses(const std::string &classes);
  const std::string &getForwardName() const;
  void setForwardName(const std::string &name);
  const std::string &getBackwardName() const;
  void setBackwardName(const std::string &name);

  int forwardCount() const;
  int backwardCount() const;
  // Every class's crossings, counted or not: label -> (forward, backward).
  std::map<int, std::pair<int, int>> tally() const;

  void process() override;

protected:
  void onStart() override;
};
