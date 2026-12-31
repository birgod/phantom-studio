#pragma once

#include "core/PhGeometry.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

struct PhSplineShape3d;

// What is done to the lines of a geometry, and what is made of them. As in
// PhGeometryModify, each takes what it is given as it is. Each line it gives
// has points of its own, which know how far along it they are: a value `along`
// from 0 to 1.
namespace PhGeometryLines {

using Geometry = PhGeometry::Ref;

// A line through the points of a spline, one point about every `step` metres,
// and one at each of its corners. Their `normal` is up there, and where they
// are not all as large they have a `size`.
PH_API Geometry curve(const PhSplineShape3d &shape, float step);

struct PH_API Resample {
  // Points on each line; 0 for as many as are `spacing` apart.
  int count = 0;
  float spacing = 0.1f;
  bool round = false; // bent through the points there are, else straight
};
// The same lines with their points evenly along them. Faces stay as they are.
PH_API Geometry resample(const Geometry &geometry, const Resample &how);

// The part of each line between two shares of its length. Faces stay.
PH_API Geometry carve(const Geometry &geometry, float from, float to);

struct PH_API Sweep {
  float radius = 0.05f; // times the point's `size`
  int sides = 12;
  float turns = 0.0f; // degrees it is wrung from one end to the other
  bool caps = true;
  float crease = 40.0f; // what bends more shows an edge
};
// A tube round each line. With a `profile` the outline of its faces, or its
// lines, seen from above, instead of a circle; `radius` and `sides` are not for
// it then, and it is as large as it is times the point's `size`. What a point
// of the line has, all of the ring round it has.
PH_API Geometry sweep(const Geometry &geometry, const Geometry &profile,
                      const Sweep &how);

struct PH_API Spin {
  int axis = 1; // through the origin
  int steps = 32;
  float angle = 360.0f;
  float rise = 0.0f; // along the axis, over all of it: a screw
  float crease = 40.0f;
};
// What the lines leave behind as they are turned about an axis, facing away
// from it.
PH_API Geometry spin(const Geometry &geometry, const Spin &how);

// A face within each line, from its last point back to its first.
PH_API Geometry fill(const Geometry &geometry);

enum class EdgeKind : uint8_t { All, Sharp, Border };
// The edges of its faces as lines: all of them, those that bend more than
// `over` degrees, or those with a face on one side alone. They go on through
// each point where two of them meet.
PH_API Geometry edges(const Geometry &geometry, EdgeKind kind, float over);

// The shortest way along its edges and lines from each point that `from` says
// to the nearest one of those `to` says. `lost` is how many get to none.
PH_API Geometry paths(const Geometry &geometry, std::span<const char> from,
                      std::span<const char> to, int *lost = nullptr);

// ── What grows ───────────────────────────────────────────────────────────────

// Lines drawn by a text, after every letter in it that has a rule was put in
// place of another text, again and again (an L-system).
struct PH_API Growth {
  std::string start = "F";
  // One on each line, "F = F[+F]F": of several for one letter, any.
  std::string rules;
  int times = 4;
  float length = 0.1f;  // of a step
  float angle = 25.0f;  // of a turn, degrees
  float thinner = 0.7f; // what "!" makes of the size
  float shorter = 0.8f; // what a double quote makes of the length
  float spread = 0.0f;  // by how much of itself each turn and step may differ
  uint32_t seed = 0;
};
// It begins at the origin, up. In the text a letter means, of those that do:
//   F  a step, drawn               f  a step that is not
//   + -  turned left, right        & ^  tipped forwards, back
//   \ /  rolled left, right        |  turned back
//   [ ]  a branch and its end      ! "  thinner, shorter from here on
//   L  a point by itself, for a leaf
// Points have a `size`, a `branch`, which says how many branches they are off
// the first, and `leaf`, 1 for one of those.
struct PH_API Grown {
  Geometry geometry;
  std::string error;       // of the rules; there is no geometry then
  bool isCutShort = false; // it would have been far too much
};
PH_API Grown grow(const Growth &how);

} // namespace PhGeometryLines
