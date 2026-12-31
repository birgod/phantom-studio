#pragma once

#include "core/PhBreakPattern.hpp"
#include "core/PhMesh3d.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <vector>

// What gives a mesh other triangles: cut off, closed, laid anew, of several
// one. As in PhMeshModify, each takes a mesh and gives another, or the same one
// back where there is nothing to do; vertices in one place are one point, and
// skin influences and blend shapes are not carried over.
namespace PhMeshRebuild {

using Mesh = std::shared_ptr<PhMesh3d>;

constexpr float kNowhere = std::numeric_limits<float>::infinity();

struct PH_API Slab {
  // What lies between the two along this way stays; one that is `kNowhere`, of
  // either sign, does not cut.
  PhVector3f way = PhVector3f(0.0f, 1.0f, 0.0f);
  float from = -kNowhere;
  float to = kNowhere;
};
// Closed where it is cut, with a face of the material slot `slot`; `left` is
// how many of the cuts stay open, since the mesh is open there itself. Nothing
// left is a mesh without vertices.
PH_API Mesh cut(const Mesh &mesh, const Slab &slab, bool close,
                uint32_t slot = 0, int *left = nullptr);

struct PH_API Break {
  // How far the pieces are cut apart, in units.
  float gap = 0.0f;
  uint32_t slot = 0; // of the faces inside
  int threads = 1;   // to spread the work over; the pieces are the same
  // How far the faces inside bulge in and out, in units. Two that lie on one
  // another do so alike, and their edges stay where they are.
  float rough = 0.0f;
  // How many cuts were left open, since the mesh is open there itself.
  int left = 0;
};
// The mesh in pieces: around each seed what is nearer to it than to any other,
// closed where it is cut. What does not hang together there is several.
PH_API std::vector<Mesh>
fracture(const Mesh &mesh, std::span<const PhVector3f> seeds, Break &how);
// The same, by what each piece is to have.
PH_API std::vector<Mesh> fracture(const Mesh &mesh, const PhBreakCells &cells,
                                  Break &how);
// Places in it, or between parts of it, for seeds: the same for the same
// `seed`, wherever it runs.
PH_API std::vector<PhVector3f> scatter(const Mesh &mesh, int count,
                                       uint32_t seed);

struct PH_API Push {
  float distance = 0.1f; // out; below 0 into it
  float inset = 0.0f;    // 0 as large as it was, 1 a point
  // Triangles that bend less than this against one another go as one; below 0
  // each goes by itself.
  float within = 1.0f; // degrees
  float share = 1.0f;  // of them that go at all
  float spread = 0.0f; // how much less far some of them go, 0 to 1
  uint32_t seed = 0;
  uint32_t slot = 0;           // of the sides
  std::span<const float> much; // by vertex of PhMeshModify::verticesOf()
};
// The faces pushed out of it, on sides of their own. `count` is how many.
PH_API Mesh extrude(const Mesh &mesh, const Push &push, int *count = nullptr);

struct PH_API Bevel {
  // How far from the edge each face ends; less where there is no room for it.
  float width = 0.05f;
  int steps = 1;      // 1 cuts it off straight, more round it
  float over = 30.0f; // degrees: edges that bend more than this are cut
  uint32_t slot = 0;  // of what is where the edges were
  std::span<const float> much; // by vertex of PhMeshModify::verticesOf()
};
// The edges cut off, or rounded. The end of a sheet is no edge. `count` is how
// many there were.
PH_API Mesh bevel(const Mesh &mesh, const Bevel &how, int *count = nullptr);

// The mesh and its image in the plane `at` along an axis, as one. With `cut`
// only what is above the plane counts, or, with `below`, beneath it, and the
// two halves meet there.
PH_API Mesh mirror(const Mesh &mesh, int axis, float at, bool cut, bool below);

struct PH_API Holes {
  int found = 0;
  int closed = 0;
};
// A face over every hole with no more than `mostEdges` edges around it; 0 is
// any. The edge of a sheet is one, too.
PH_API Mesh closeHoles(const Mesh &mesh, int mostEdges, Holes *holes = nullptr);

// The same shape of triangles that are all about as large as `cell`, but no
// finer than `mostCells` along the longest side; `used` tells. Parts that go
// through one another become one, and what is thinner than a cell is lost.
// `grow` is how much thicker it gets all over, 0 or more. The colour of a
// place goes along; the UV is the place from the front, in units.
PH_API Mesh remesh(const Mesh &mesh, float cell, float grow = 0.0f,
                   int mostCells = 160, float *used = nullptr);

struct PH_API Part {
  Mesh mesh;
  PhMatrix4f place;
  uint32_t slots = 0; // added to its material slots
};
// All of them as one, the triangles facing the same way. Lines are left out.
PH_API Mesh join(std::span<const Part> parts);
// The same mesh with one sub-mesh for each material slot.
PH_API Mesh bySlot(const Mesh &mesh);

// Where `solid` is above 0, in a box of `size` about the origin, closed at its
// sides. `cell`, `mostCells` and `used` as for remesh().
PH_API Mesh surfaceOf(const std::function<double(const PhVector3f &)> &solid,
                      const PhVector3f &size, float cell, int mostCells = 96,
                      float *used = nullptr);

enum class Layout : uint8_t { Flat, Box, Cylinder, Sphere };
struct PH_API Laying {
  Layout layout = Layout::Box;
  int axis = 1;
  bool fit = true; // else once a unit
  PhVector2f repeat{1.0f, 1.0f};
  PhVector3f low, high; // the box of what it is laid on
};
// Where on a picture the corners of one face are, which faces `normal`'s way.
PH_API void layFace(const Laying &how, std::span<const PhVector3f> at,
                    const PhVector3f &normal, std::span<PhVector2f> uv);
// Texture coordinates anew: thrown on along an axis (0 is X), from all six
// sides, or rolled around it. The picture lies once over the whole mesh, or,
// unless `fit`, once a unit; `repeat` is how many times that.
PH_API Mesh layOut(const Mesh &mesh, Layout layout, int axis, bool fit,
                   const PhVector2f &repeat);

} // namespace PhMeshRebuild
