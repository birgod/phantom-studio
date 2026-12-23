#pragma once

#include "core/PhMesh3d.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <span>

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

// Every vertex to where `to` puts it. Its normal turns as the surface around it
// does. Lines are moved too.
PH_API Mesh move(const Mesh &mesh,
                 const std::function<PhVector3f(const PhVector3f &)> &to);

// Every point along the way the surface faces there, as far as `height` says
// for its vertex; for several in one place, the mean.
PH_API Mesh
displace(const Mesh &mesh,
         const std::function<float(const PhMesh3d::Vertex &)> &height);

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
