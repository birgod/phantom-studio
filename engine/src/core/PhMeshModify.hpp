#pragma once

#include "core/PhMesh3d.hpp"
#include "math/PhAABB.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

class PhImage;

// What is done to a mesh as a whole: each takes one and gives another, or the
// same one back where there is nothing to do. Vertices in one place are one
// point, whatever their normals and texture coordinates: a mesh cut along a
// seam or a hard edge stays closed there. Skin influences and blend shapes are
// not carried over; they are applied before.
namespace PhMeshModify {

using Mesh = std::shared_ptr<PhMesh3d>;

// Every triangle in four, `levels` times. Round (Loop's scheme) draws the
// surface smooth between its points, which goes for edges too, but for the
// ones that bend more than `creaseDegrees` and for its border; otherwise it
// keeps its shape. Stops before it has more than `mostTriangles`; `reached`
// is how often it was done.
PH_API Mesh subdivide(const Mesh &mesh, int levels, bool round,
                      float creaseDegrees = 180.0f,
                      size_t mostTriangles = 2'000'000, int *reached = nullptr);

// Each point towards the middle of the ones it is joined to: noise goes, and
// with it, unless `keepVolume`, the size of the whole. The border stays.
PH_API Mesh smooth(const Mesh &mesh, int times, float strength,
                   bool keepVolume);

enum class Facing : uint8_t {
  Keep,    // the side the normals are on, as most of them have it
  Outward, // each part by itself, its triangles turned to agree
  Inward,  // the same, from within
};
struct PH_API Shading {
  size_t hard = 0;   // edges between two triangles that show as one
  size_t turned = 0; // triangles that were the other way round
  size_t torn = 0;   // edges whose two triangles face different sides
};
// Its normals anew, from the triangles alone: smooth, but for the edges that
// bend more than `creaseDegrees`; 0 has every face flat. A sheet, flat or bent
// a little, has no outside, and keeps the side most of its normals are on.
PH_API Mesh shade(const Mesh &mesh, float creaseDegrees, Facing facing,
                  Shading *shading = nullptr);

// Every vertex to where `to` puts it. Its normal turns as the surface around it
// does. Lines are moved too.
PH_API Mesh move(const Mesh &mesh,
                 const std::function<PhVector3f(const PhVector3f &)> &to);

enum class DeformKind : uint8_t { Twist, Bend, Taper };
struct PH_API Deform {
  DeformKind kind = DeformKind::Twist;
  int axis = 1;           // through the origin
  float angle = 90.0f;    // degrees, one end against the other
  float direction = 0.0f; // degrees about the axis: which way it bends
  float width = 0.5f;     // of a taper's far end
  // Where along the box it begins and ends, 0 to 1. What is before stays, what
  // is after goes along.
  float from = 0.0f;
  float to = 1.0f;
};
// Where each place goes, for move(). Empty when the box is flat along the axis.
PH_API std::function<PhVector3f(const PhVector3f &)>
deforming(const Deform &how, const PhAABB &bounds);

// Every point along the way the surface faces there, as far as `height` says
// for its vertex; for several in one place, the mean.
PH_API Mesh
displace(const Mesh &mesh,
         const std::function<float(const PhMesh3d::Vertex &)> &height);

// Its vertices as what is done to it has them, one after the other.
PH_API std::vector<PhMesh3d::Vertex> verticesOf(const PhMesh3d &mesh);

// As far from `from` to `to`, which something here made of it, as `shares` says
// for each of verticesOf(from), 0 to 1; for several in one place, the mean.
// Null where `to` has other triangles: there is no way between the two.
PH_API Mesh partWay(const Mesh &from, const Mesh &to,
                    std::span<const float> shares);

// What a picture has at a texture coordinate, between its pixels, as it is
// kept; outside of 0 to 1 it is repeated.
PH_API PhColor colorAt(const PhImage &picture, const PhVector2f &uv);
// How bright that is.
PH_API float brightness(const PhImage &picture, const PhVector2f &uv);

// ── Metaballs ────────────────────────────────────────────────────────────────

// A ball, or what `place` makes of one of radius 1.
struct PH_API Ball {
  PhMatrix4f place;
};

// The surface around the balls. One alone is as large as it says; from
// `reach` radii off its surface it feels another, and they flow together.
// Sampled every `cell`, or as coarsely as `mostCells` along the longest side
// needs, which `used` tells. The UV is the place from the front, in units.
PH_API Mesh metaballs(std::span<const Ball> balls, float reach, float cell,
                      int mostCells = 160, float *used = nullptr);

} // namespace PhMeshModify
