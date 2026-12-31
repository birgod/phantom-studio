#pragma once

#include "core/PhGeometry.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

class PhMesh3d;

// What makes one geometry of another: each takes what it is given as it is and
// gives something new, the same one back where there is nothing to do. The same
// comes of the same, wherever it runs.
namespace PhGeometryModify {

using Geometry = PhGeometry::Ref;

constexpr size_t kMostPoints = 5'000'000;

// ── To and from a mesh ───────────────────────────────────────────────────────

// Vertices in one place are one point; their normals, texture coordinates and
// colours are the corners'. With `joinFlat` triangles that lie in one plane and
// look like one face are one: a box has six. Lines come along; skin influences
// and blend shapes do not.
PH_API Geometry fromMesh(const PhMesh3d &mesh, bool joinFlat = false);

// To be drawn: its copies written out, its faces as triangles, a sub-mesh for
// each material. Where there are no normals it is flat. Lines are left out
// unless they are all there is. Beyond kMostPoints it ends, and `cutShort` says
// so. `points` has the point each vertex is at, of written(geometry).
PH_API std::shared_ptr<PhMesh3d>
toMesh(const Geometry &geometry, bool *cutShort = nullptr,
       std::vector<uint32_t> *points = nullptr);

// Triangles of a face, by places among its corners; empty for a line. Those of
// a hollow face stay within it.
PH_API void triangulate(const PhGeometry &geometry, size_t face,
                        std::vector<uint32_t> &corners);

// ── What to start from ───────────────────────────────────────────────────────

// Flat, facing up, in as many faces as asked for.
PH_API Geometry grid(float width, float depth, int columns, int rows);
// One face with that many corners, facing up; as a line that closes, `isLine`.
PH_API Geometry circle(float radius, int corners, bool isLine);
// From one place to another, with that many points.
PH_API Geometry line(const PhVector3f &from, const PhVector3f &to, int points);

// ── Looking at it ────────────────────────────────────────────────────────────

struct PH_API Facing {
  std::vector<PhVector3f> normals; // of length 1, or 0 for a line
  std::vector<float> areas;
  std::vector<PhVector3f> middles;
};
PH_API Facing facingOf(const PhGeometry &geometry);
// Of each point: its own, or the mean of what is around it.
PH_API std::vector<PhVector3f> pointNormals(const PhGeometry &geometry);

// ── As a whole ───────────────────────────────────────────────────────────────

PH_API Geometry transform(const Geometry &geometry, const PhMatrix4f &by);
// Its points elsewhere, as many. A normal turns as the surface around it does.
PH_API Geometry moved(const Geometry &geometry,
                      std::vector<PhVector3f> positions);
// All of them as one. What some have no values for is white, of size 1, faces
// as it did, or else is 0.
PH_API Geometry merge(std::span<const Geometry> all);
// Its copies as points and faces. A copy's colour goes over the shape's.
PH_API Geometry written(const Geometry &geometry, bool *cutShort = nullptr);
// What `stays` says of each of the part. A face goes with any of its points,
// and points with the last face they had.
PH_API Geometry keep(const Geometry &geometry, PhGeometryPart part,
                     std::span<const char> stays);

// ── More of it ───────────────────────────────────────────────────────────────

struct PH_API Scatter {
  float count = 100.0f;
  bool perSquareMetre = false;
  uint32_t seed = 0;
  std::span<const float> much; // of each face, or none for all the same
  // No two are nearer to each other: fewer come of it where it is full.
  float spacing = 0.0f;
};
// Points all over its faces, each with the values of the place it is at, and
// the way that faces.
PH_API Geometry scatter(const Geometry &geometry, const Scatter &how);

// As many of its points as fit with no two nearer to each other than that.
PH_API Geometry apart(const Geometry &geometry, float spacing, uint32_t seed);

struct PH_API Placing {
  // Upright along the normal of the point, rather than along Y.
  bool facesOut = true;
  float size = 1.0f;
  float sizeSpread = 0.0f; // how much smaller some are, 0 to 1
  float turnSpread = 0.0f; // how far some are turned about their Y, degrees
  uint32_t seed = 0;
};
// The shape once on every point, as large and turned as the point's `size` and
// `rotation` say. What else a point has, its copy has.
PH_API Geometry copyTo(const Geometry &points, const Geometry &shape,
                       const Placing &how);

struct PH_API Push {
  float distance = 0.1f; // out; below 0 into it
  float inset = 0.0f;    // 0 as large as it was, 1 a point
  // Faces beside each other go as one, which `inset` has no part in.
  bool together = false;
  std::span<const float> much; // of each face how far, 0 for one that stays
};
// Faces pushed out, on sides of their own. They have a `top` that is 1 then,
// and the new ones a `side`.
PH_API Geometry extrude(const Geometry &geometry, const Push &push);

} // namespace PhGeometryModify
