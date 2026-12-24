#pragma once

#include "PhLaserPlan.hpp"
#include "PhLaserSafety.hpp"

#include <functional>
#include <memory>
#include <vector>

// A picture over and over, as points without an end: a new one once the one
// before is drawn, with the dark way there, and all of them through
// PhLaserSafety.
class PhLaserStream {
public:
  // What to draw next, or null for nothing; asked whenever one is done.
  using Next = std::function<std::shared_ptr<const PhLaserPlan>()>;

  explicit PhLaserStream(Next next) : _picture(std::move(next)) {}

  void setLimits(PhLaserLimits limits) { _safety.setLimits(std::move(limits)); }
  void setJumpStep(float step) { _jumpStep = step; }

  // The next `count` points, after those in `out`.
  void take(size_t count, std::vector<PhLaserPoint> &out);
  // From the middle, dark for a moment: a projector that was off begins there.
  void restart();

  // How many points it takes to go through what is drawn now, there and back; 0
  // for nothing.
  size_t round() const { return _round; }
  size_t stopped() const { return _safety.stopped(); }

private:
  void refill();

  Next _picture;
  PhLaserSafety _safety;
  float _jumpStep = 0.04f;
  std::vector<PhLaserPoint> _ahead;
  size_t _taken = 0; // of those
  PhVector2f _at{0.0f, 0.0f};
  size_t _round = 0;
};
