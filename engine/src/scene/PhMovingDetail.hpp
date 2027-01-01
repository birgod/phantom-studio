#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <limits>

// How coarse a view's meshes are drawn while the view, or something in it, is
// being moved: where its pictures come too late for that to be smooth, coarser
// step by step until they do not. At rest it is drawn once more as it is meant
// to be. Times are in nanoseconds, of one clock.
class PH_API PhMovingDetail {
public:
  // Of the picture about to be drawn: how many times the error it may have at
  // rest (PhRender3dContext::meshError). `isMoved` since the one before; and
  // `isLate` when that one, rather than who moves it, held this one up.
  float next(bool isMoved, bool isLate, int64_t now, int64_t period);
  // Whether it rests, and what it shows is from when it did not.
  bool isOwed(int64_t now) const { return _shown > 1.0f && isAtRest(now); }

  // Long enough for a hand that only halts.
  static constexpr int64_t kRest = 250'000'000;
  static constexpr float kCoarsest = 4.0f;

private:
  bool isAtRest(int64_t now) const { return now - _movedAt > kRest; }

  // Far enough back for the first to be at rest, and no more: it is taken off.
  int64_t _movedAt = std::numeric_limits<int64_t>::min() / 2;
  int64_t _drawnAt = 0;
  int _step = 0;
  int _late = 0; // pictures that came late, less those that did not
  float _shown = 1.0f;
};