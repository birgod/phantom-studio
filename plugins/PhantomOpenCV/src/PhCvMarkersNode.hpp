#pragma once

#include <core/PhRef.hpp>
#include <graph/PhAsyncGraphNode.hpp>
#include <resource/PhResource.hpp>
#include "PhCvMarkers.hpp"

#include <memory>
#include <string>

// Printed markers in a picture (ArUco, AprilTag): which, where, and how turned.
// On a thread of its own, the newest picture each time.
//
// `markers` is a tensor with a row for each, by id: id, centre x and y, size
// (its side) in pixels, and turn, clockwise in degrees. `outlines` has their
// four corners (x, y), from the printed top left on, clockwise, and
// `outlineMarkers` the row of `markers` each is of: points and line of Draw
// Line. `frame` has them as an Objects frame with their own ids (x across, y as
// its z, in pixels), for Objects Filter and Object OSC Send, and `appeared` /
// `disappeared` pulse with the id in `id`, once for each.
//
// `found`, `center`, `turn`, `position` and `rotation` are of `marker` alone.
//
// Given the lens -- `camera`, a Camera Sensor's frame, or `lens` -- and the
// markers' printed size, `poses` has a row for each: position in metres and
// rotation in degrees, in the axes of a camera node, so of a node held by the
// one that is the camera. Rotation 0 faces the camera, the right way up.
class PhCvMarkersNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCvMarkersNode();
  ~PhCvMarkersNode() override;

  PhCvMarkerSet markerSet() const;
  void setMarkerSet(PhCvMarkerSet set);
  bool inverted() const;
  void setInverted(bool inverted);
  // -1: whichever is the largest.
  int marker() const;
  void setMarker(int id);
  float lostTime() const;
  void setLostTime(float seconds);
  // Metres along a side, of the black.
  float markerSize() const;
  void setMarkerSize(float metres);
  PhRef<PhResource> lens() const;
  void setLens(PhRef<PhResource> lens);
  float zoom() const;
  void setZoom(float zoom);
  float focus() const;
  void setFocus(float focus);

  std::string lensOptions() const;
  bool readsRings() const;

  bool needsGraphTick() const override;
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
