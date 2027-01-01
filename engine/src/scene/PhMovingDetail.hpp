#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhViewQuality.hpp"

#include <cstdint>
#include <limits>

// How much of a view is drawn while the view, or something in it, is being
// moved: where its pictures come too late for that to be smooth, its meshes are
// coarser step by step until they do not, and at last it has fewer pixels. At
// rest it is drawn once more as it is meant to be. Times are in nanoseconds, of
// one clock.
class PH_API PhMovingDetail {
public:
  struct Detail {
    // How many times the error its meshes may have (PhRender3dContext::
    // meshError), in pixels of the picture drawn.
    float coarseness = 1.0f;
    // The pixels it is drawn with, along either side, to those it is shown in.
    float resolution = 1.0f;
    bool operator==(const Detail &) const = default;
  };

  // Of the picture about to be drawn. `isMoved` since the one before; and
  // `isLate` when that one, rather than who moves it, held this one up.
  Detail next(PhViewQuality quality, bool isMoved, bool isLate, int64_t now,
              int64_t period);
  // Whether it rests, and what it shows is from when it did not.
  bool isOwed(int64_t now) const {
    return _shown != atRest(_quality) && isAtRest(now);
  }
  static Detail atRest(PhViewQuality quality);

  // Long enough for a hand that only halts.
  static constexpr int64_t kRest = 250'000'000;

private:
  bool isAtRest(int64_t now) const { return now - _movedAt > kRest; }

  PhViewQuality _quality = PhViewQuality::Auto;
  // Far enough back for the first to be at rest, and no more: it is taken off.
  int64_t _movedAt = std::numeric_limits<int64_t>::min() / 2;
  int64_t _drawnAt = 0;
  int _step = 0;
  int _late = 0; // pictures that came late, less those that did not
  Detail _shown;
};
