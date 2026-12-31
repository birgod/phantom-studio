#pragma once

#include "core/PhBreakPattern.hpp"
#include "core/PhGeometry.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <vector>

class PhMesh3d;

// What gives a geometry other faces, or the ones it has another look. As in
// PhGeometryModify, each takes what it is given as it is, and gives the same
// back where there is nothing to do.
namespace PhGeometryRebuild {

using Geometry = PhGeometry::Ref;

// ── Its faces as they are ────────────────────────────────────────────────────

struct PH_API Subdivide {
  int levels = 1;
  // Drawn smooth between its points (Catmull and Clark's scheme), its border
  // too, but for the edges that bend more than `crease` degrees. Otherwise it
  // keeps its shape.
  bool round = true;
  float crease = 180.0f;
  size_t mostFaces = 2'000'000;
};
// Every face in as many as it has corners, all of four. Lines stay as they are.
// `reached` is how often it was done before there were too many.
PH_API Geometry subdivide(const Geometry &geometry, const Subdivide &how,
                          int *reached = nullptr);

enum class Facing : uint8_t {
  Keep,
  Outward, // each part by itself, its faces turned to agree
  Inward,
};
struct PH_API Shading {
  size_t hard = 0;   // edges that show as one
  size_t turned = 0; // faces that were the other way round
};
// Normals anew from its faces: smooth, but for the edges that bend more than
// `crease` degrees; 0 has every face flat. A sheet has no outside, and keeps
// the side most of its faces are on.
PH_API Geometry shade(const Geometry &geometry, float crease, Facing facing,
                      Shading *shading = nullptr);

struct PH_API Smooth {
  int times = 10;
  float strength = 0.5f;
  bool keepVolume = true;      // only what is small goes
  std::span<const float> much; // of each point, or none for all the same
};
// Each point towards the middle of the ones it is joined to. The border of a
// sheet stays, and so do the ends of a line.
PH_API Geometry smooth(const Geometry &geometry, const Smooth &how);

// Every point to where `to` puts it, or as far there as `much` says.
PH_API Geometry move(const Geometry &geometry,
                     const std::function<PhVector3f(const PhVector3f &)> &to,
                     std::span<const float> much = {});

// Which of its parts that hang together each face is of, from 0, as a value of
// its faces and of its points. `count` is how many there are.
PH_API Geometry number(const Geometry &geometry, const std::string &column,
                       int *count = nullptr);

// Taken apart, its copies written out: into what has the same value in a column
// of its faces or else of its points, in the order of the values, or without
// that column into its parts that hang together, which have a `piece` then.
PH_API std::vector<Geometry> split(const Geometry &geometry,
                                   const std::string &column);
// Into each of its faces and lines, or each of its points, by itself.
PH_API std::vector<Geometry> each(const Geometry &geometry,
                                  PhGeometryPart part);

struct PH_API Sticking {
  float above = 0.0f; // the surface
  // Points further away than this stay where they are.
  float within = std::numeric_limits<float>::infinity();
  bool turn = false;           // their `normal` is that of the surface
  std::span<const float> much; // of each point, or none for all the way
};
// Each point to the place on another that is nearest to it.
PH_API Geometry stick(const Geometry &geometry, const Geometry &onto,
                      const Sticking &how);

// ── Values ───────────────────────────────────────────────────────────────────

// How far each point is from another, as a value of its own. Nothing is as far
// as `most`, where the other has nothing.
PH_API Geometry measure(const Geometry &geometry, const Geometry &to,
                        const std::string &column, float most);

struct PH_API Copying {
  std::vector<std::string> names; // none for all but normals
  PhGeometryPart part = PhGeometryPart::Points;
  // Further away than this a place keeps what it has.
  float within = std::numeric_limits<float>::infinity();
};
// The values of another at the place of it that is nearest to each of the part.
// `missing` are the names it has no values for.
PH_API Geometry copyValues(const Geometry &to, const Geometry &from,
                           const Copying &how,
                           std::vector<std::string> *missing = nullptr);

// ── By way of a mesh ─────────────────────────────────────────────────────────

using Mesh = std::shared_ptr<PhMesh3d>;
// `much` is by vertex of the mesh.
using Change =
    std::function<Mesh(const Mesh &mesh, std::span<const float> much)>;

// What `change` makes of its faces, with the values it had at the nearest
// place. Its lines, and points of no face, come along as they are. `much` is
// by point of written(geometry), or none.
PH_API Geometry throughMesh(const Geometry &geometry, const Change &change,
                            std::span<const float> much = {});

struct PH_API Broken {
  int pieces = 0;
  int left = 0; // cuts that stay open, since it is open there itself
};
struct PH_API Break {
  PhBreakCells cells;
  float gap = 0.0f;
  float rough = 0.0f; // of the faces inside (PhMeshRebuild::Break)
  int slot = 0;       // material of the faces inside
  float apart = 0.0f; // how much further each is from the middle of it all
  int threads = 1;    // to spread the work over; what comes of it is the same
};
// In pieces, each what one of the cells has of it. Its faces have the number of
// their `piece`, and those within an `inside` of 1.
PH_API Geometry fracture(const Geometry &geometry, const Break &how,
                         Broken *broken = nullptr);

struct PH_API Slab {
  PhVector3f way{0.0f, 1.0f, 0.0f};
  // What is between them along the way stays, as shares of its length.
  float from = 0.0f, to = 1.0f;
  bool close = true;
  int slot = 0;
};
// Cut off. The faces that close it have an `inside` of 1.
PH_API Geometry cut(const Geometry &geometry, const Slab &slab,
                    int *left = nullptr);

// It and its image in the plane `at` along an axis, as one. With `cut` only
// what is above the plane counts, or, with `below`, beneath it, and the two
// halves meet there.
PH_API Geometry mirror(const Geometry &geometry, int axis, float at, bool cut,
                       bool below);

// ── Pictures ─────────────────────────────────────────────────────────────────

enum class Layout : uint8_t { Flat, Box, Cylinder, Sphere };
// Texture coordinates anew, as PhMeshRebuild::layOut().
PH_API Geometry layOut(const Geometry &geometry, Layout layout, int axis,
                       bool fit, const PhVector2f &repeat);

} // namespace PhGeometryRebuild
