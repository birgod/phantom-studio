#pragma once

#include "cv/PhBoxTrackingProvider.hpp"
#include "math/PhRect.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhImage;

// How much two boxes are one: their overlap over their union, 0..1.
PH_API float phBoxOverlap(const PhRectf &a, const PhRectf &b);

// The box within a picture of width x height: what lies outside is cut off.
PH_API PhRectf phBoxWithin(const PhRectf &box, int width, int height);

// One thing followed through pictures with a way (PhBoxTrackingProvider.hpp),
// whatever the way. Not to be run from two threads at once.
class PH_API PhBoxFollower {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhBoxFollower(std::unique_ptr<PhBoxTrackerStep> step);
  ~PhBoxFollower();

  // A way that says how sure it is: less sure than this is lost.
  void setMinScore(float score);

  // Learns what is in `box` (pixels of `picture`; cut to the picture). False
  // with the reason when the box is empty there or the way could not start.
  bool start(const std::shared_ptr<const PhImage> &picture, const PhRectf &box,
             std::string &error);
  // Where it is in this picture. False with the reason when the way could not
  // run; lost is not a failure (found() says so). Nothing is done before a
  // start.
  bool follow(const std::shared_ptr<const PhImage> &picture,
              std::string &error);

  bool started() const;
  // Whether it was found in the last picture; where it was last found.
  bool found() const;
  const PhRectf &box() const;
  // How sure the way is, 0..1; -1 for a way that does not say.
  float score() const;
  // The way's own time on the last picture, in milliseconds.
  float milliseconds() const;
};
