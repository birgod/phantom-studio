#pragma once

#include "cv/PhLineCounting.hpp"
#include "reflection/PhApi.hpp"
#include "scene/2d/PhComponent2d.hpp"

#include <map>
#include <memory>
#include <string>
#include <utility>

class PhDetectionTrackerComponent2d;

/**
 * @brief Counts the tracks that cross a line laid over the picture
 *
 * The line is its node's x axis, `length` long about the node's origin: it is
 * placed, turned and stretched with the node, over the picture of the
 * Detection Tracker on this node or the nearest above it. Crossing it towards
 * the node's +y -- the way the drawn arrow points -- is forward (`forwardName`,
 * "enter"), the other way backward. Counted as PhLineCounter counts: a track
 * is the point at `anchor` down its box, on one side only once more than
 * `margin` of the picture's pixels from the line, by the group of classes it
 * was found as most.
 *
 * Each crossing that counts adds to `crossings` and says what it was in
 * `lastId`, `lastLabel` and `lastEvent`: what a graph reading them (Get
 * Property) sends on.
 */
class PH_API PhCountingLineComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCountingLineComponent2d();
  ~PhCountingLineComponent2d() override;

  float getLength() const;
  void setLength(float length);
  float getAnchor() const;
  void setAnchor(float anchor);
  float getMargin() const;
  void setMargin(float pixels);
  int getMinHits() const;
  void setMinHits(int hits);
  float getMinShare() const;
  void setMinShare(float share);
  const std::string &getClasses() const;
  void setClasses(const std::string &classes);
  const std::string &getForwardName() const;
  void setForwardName(const std::string &name);
  const std::string &getBackwardName() const;
  void setBackwardName(const std::string &name);

  int getForwardCount() const;
  int getBackwardCount() const;
  int getNet() const;
  // Counted crossings either way: one more for each.
  int getCrossings() const;
  int getLastId() const;
  const std::string &getLastLabel() const;
  const std::string &getLastEvent() const;
  // "car enter 3 exit 1, boat enter 1 exit 0": every class, counted or not.
  std::string getSummary() const;
  // The last counted crossings, oldest first, one a line: its number (as
  // `crossings` counted it), the event, the class and the track's id, split by
  // tabs ("12\tenter\tcar\t31"). What a graph (Line Crossings) passes on one by
  // one, none missed between two of its frames.
  const std::string &getRecentCrossings() const;
  const std::map<int, std::pair<int, int>> &tally() const;
  void resetCounts();

  // The line in the tracker's picture, start to end, as PhLineCounter has it
  // (forward is to its right): zero without a tracker.
  std::pair<PhVector2f, PhVector2f> pixelLine() const;
  // The tracker it counts the tracks of.
  PhDetectionTrackerComponent2d *tracker() const;

  void onUpdateContent() override;
  void onStart() override;
  std::optional<PhRectf> localBounds() const override;
  void drawGizmo(const PhGizmo2dContext &context) override;
};
