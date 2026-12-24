#pragma once

#include "PhLaserLines.hpp"
#include "PhLaserWall.hpp"

#include <cstddef>
#include <vector>

// Where the beam is told to be next, and what light it has there: places from
// -1 to 1, X to the right and Y up, light from 0 to 1. A projector takes so
// many of them a second, the same time for each.
struct PhLaserPoint {
  float x = 0.0f, y = 0.0f;
  float r = 0.0f, g = 0.0f, b = 0.0f;

  bool isLit() const { return r > 0.0f || g > 0.0f || b > 0.0f; }
  bool operator==(const PhLaserPoint &) const = default;
};

// Where the projector has to point for the corners of an upright square on the
// wall: for one that looks at it from the side, some are further in. As they
// are, it looks at it straight on.
struct PhLaserCorners {
  PhVector2f topLeft{-1.0f, 1.0f};
  PhVector2f topRight{1.0f, 1.0f};
  PhVector2f bottomRight{1.0f, -1.0f};
  PhVector2f bottomLeft{-1.0f, -1.0f};

  // Whether a square can look like that, from anywhere: none of them lies
  // between the others, or on the wrong side.
  bool arePossible() const;
  bool operator==(const PhLaserCorners &) const = default;
};

// How the picture lies on the wall: mirrored, made as large as `size` says,
// turned to the right, then moved.
struct PhLaserPlacement {
  PhVector2f size{1.0f, 1.0f};
  PhVector2f position{0.0f, 0.0f};
  float turn = 0.0f; // degrees
  bool mirrorX = false, mirrorY = false;
  // What of the wall is not flat, in the square between the corners.
  PhLaserWall wall{};
  // From the wall to the projector, last.
  PhLaserCorners corners{};

  // On the wall, as if it were flat.
  PhVector2f operator()(const PhVector2f &place) const;
  bool operator==(const PhLaserPlacement &) const = default;
};

// The mirrors that move the beam have a weight: told to be somewhere, they are
// there a little later. So it goes in steps, waits where a line turns, and is
// dark for a moment before a line begins.
struct PhLaserPace {
  // How far apart two points are at most, across the whole width as 1: on a
  // line, and on the dark way to the next.
  float lineStep = 0.01f;
  float jumpStep = 0.04f;
  // Points more where a line goes back the way it came; half as many at a right
  // angle, and none where it hardly bends.
  int cornerPoints = 8;
  // Dark ones before a line begins, and half as many after it ended.
  int endPoints = 6;

  bool operator==(const PhLaserPace &) const = default;
};

// The points of a picture once through, from where its first line begins to
// where its last one ends.
struct PhLaserPlan {
  std::vector<PhLaserPoint> points;
  size_t lines = 0;
  size_t leftOut = 0; // of the lines, those there was no room for

  bool empty() const { return points.empty(); }
};

// The lines are cut off at the edge of what the projector reaches, and drawn in
// an order in which the dark ways between them are short: always the one that
// is nearest next, from whichever end, or from any place of a closed one. With
// corners that are not possible there is nothing.
PhLaserPlan phLaserPlan(const PhLaserLines &lines,
                        const PhLaserPlacement &placement,
                        const PhLaserPace &pace, size_t mostPoints);

// The dark way from one place to another, without the first: slow at its ends.
// Nothing where they are the same.
void phLaserJump(std::vector<PhLaserPoint> &out, const PhVector2f &from,
                 const PhVector2f &to, float jumpStep);
