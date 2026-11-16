#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Keeps an id on each of many things found picture after picture: blobs (Find
// Blobs), people (Detect People), faces (Detect Faces) -- anything given as a
// tensor of boxes, x, y, width and height first. The same follower the floor
// trackers use (PhObjectTracker): where each was going, which box is which
// when two cross, a moment's grace for one hidden or missed.
//
// Distances are in the boxes' own units: pixels from a picture.
//
// Out: `objects`, a row for each, by id: id, centre x and y, velocity x and y
// (a second), width, height, motion (0 moving, 1 settling, 2 stopped) and
// whether it was seen in this picture; `frame`, the same as an Objects frame
// (x across, y as its z), for Object OSC Send; `appeared` / `disappeared`
// with the id in `id`, once for each.
class PH_API PhTrackObjectsNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTrackObjectsNode();
  ~PhTrackObjectsNode() override;

  float getTrackDistance() const;
  void setTrackDistance(float distance);
  float getAppearTime() const;
  void setAppearTime(float seconds);
  float getLostTime() const;
  void setLostTime(float seconds);
  float getStopSpeed() const;
  void setStopSpeed(float speed);

  void process() override;

protected:
  void onStart() override;
};
