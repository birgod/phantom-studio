#pragma once

#include "core/PhColor.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

class PhSplinePath3d;

// Where the copies of a mesh stand.
enum class PhMeshCopyLayout {
  Grid,      // in rows along x, y and z, about the middle
  Circle,    // round +Y, the first at +Z
  Line,      // from the node to a point
  Surface,   // all over a mesh another node shows
  Points,    // one on each point of a cloud
  Given,     // all at the node: only what the data says moves them
  Spline,    // along one another node has (PhSplineComponent3d)
  Particles, // one on each particle another node sends out
  Volume,    // in a grid that fills a mesh another node shows
  Steps,     // each the same step on from the one before it
  Pieces,    // each piece of what another node shows in its own place: the
             // letters of a text (PhTextComponent3d), or what a
             // fracture leaves (PhMeshFractureComponent3d)
};

// Which of several meshes each copy is, while no data says.
enum class PhMeshCopyChoice {
  InTurn, // the first, the second... and from the first again
  Random, // each draws its own, as often one as another
};

// A copy as it stands in its place, laid out as the GPU reads it: three rows of
// the matrix that takes the mesh there, and the colour that multiplies its own,
// as linear light. All of it zero is one that is not shown.
struct PhMeshCopy {
  float rows[12]{};
  float color[4]{};
};
static_assert(sizeof(PhMeshCopy) == 64);

// What each copy has of its own, from outside: a graph, a tracker. The first
// of a list is the first copy's; a list shorter than there are copies goes
// round again, and an empty one says nothing.
struct PH_API PhMeshCopyData {
  std::vector<PhVector3f> positions; // from its place, along its own axes
  std::vector<PhQuaternionf> rotations;
  std::vector<PhVector3f> scales; // below 0 is 0
  std::vector<PhColor> colors;    // as seen on screen
  std::vector<uint8_t> shown;     // 0: not
  // Which of the meshes it is, the first being 0; past the last they go round.
  std::vector<int32_t> shapes;

  // How many copies it is for: as many as the longest list.
  size_t count() const;
  bool operator==(const PhMeshCopyData &) const = default;
};

// How many copies of a mesh there are, where, and how alike.
struct PH_API PhMeshCopySettings {
  // 64 MB of the GPU's memory, twice.
  static constexpr int MostCopies = 1'000'000;

  PhMeshCopyLayout layout = PhMeshCopyLayout::Grid;
  PhVector3i gridCount{5, 1, 5};
  PhVector3f spacing{1.5f, 1.5f, 1.5f};
  int count = 12; // Circle, Line, Surface, Spline, Steps
  float radius = 3.0f;
  float arc = 360.0f; // degrees
  PhVector3f lineEnd{10.0f, 0.0f, 0.0f};
  // From each to the next, along the axes of the one before and as large as it
  // is: moved, then turned (degrees), then sized. The first is at the node.
  PhVector3f stepMove{1.0f, 0.25f, 0.0f};
  PhVector3f stepRotation{0.0f, 30.0f, 0.0f};
  float stepScale = 1.0f;
  int maxCopies = 10000; // Points, Particles, Volume
  // How far they have gone along the spline, as from each to the next: 1 has
  // each where the one after it was. One that goes over the end comes in again
  // at the beginning.
  float slide = 0.0f;
  // Turned with the place it is in: outwards on a circle, along a line,
  // upright on a surface.
  bool align = true;

  // Each draws its own between the two, and up to so many degrees either way
  // round each axis.
  PhVector2f sizeRange{1.0f, 1.0f};
  PhVector3f randomRotation{0.0f, 0.0f, 0.0f};
  int seed = 0;
  PhMeshCopyChoice choice = PhMeshCopyChoice::InTurn;

  PhColor tint{1.0f, 1.0f, 1.0f, 1.0f};

  bool operator==(const PhMeshCopySettings &) const = default;

  // Whether there is one on each of what the source has many of.
  bool isOnEach() const {
    return layout == PhMeshCopyLayout::Points ||
           layout == PhMeshCopyLayout::Particles;
  }
  // Whether the places are on what another node shows, known to the GPU alone.
  bool isOnSource() const {
    return layout == PhMeshCopyLayout::Surface || isOnEach();
  }
  // How many steps there are before one is a million times as large or as small
  // as the first: past them there is nothing to see, and soon no number for it.
  uint32_t mostSteps() const;
  // How many there are, with `points` in the cloud, or room for so many
  // particles, or so many places inside, or pieces, and `given` in the data.
  uint32_t copies(size_t points, size_t given) const;
  // Every how manyth point of a cloud has one, so that they are within
  // maxCopies and spread over all of it.
  uint32_t pointStride(size_t points) const;

  // Which of so many meshes the `i`th is.
  uint32_t shapeOf(uint32_t i, uint32_t shapes,
                   const PhMeshCopyData &data) const;

  // The first `count` of them: in the node's space, or on a source each in
  // its own place there. On a spline in the space `path` is in, each turned
  // and sized by `stand` where it is; without one there are none. In a volume
  // and of pieces the same, one at each of the places `inside`.
  std::vector<PhMeshCopy>
  place(uint32_t count, const PhMeshCopyData &data,
        const PhSplinePath3d *path = nullptr,
        const PhMatrix4f &stand = PhMatrix4f::Identity(),
        const std::vector<PhVector3f> *inside = nullptr) const;
};
