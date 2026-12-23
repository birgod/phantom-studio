#pragma once

#include "core/PhMesh3d.hpp"
#include "core/PhOutlines.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

// Flat shapes given a thickness: the letters of a text, a drawn outline. Their
// front is towards -Z, where X is to the right and Y up.
namespace PhMeshExtrude {

using PhOutlines::Outline;

struct PH_API Settings {
  // From front to back, half of it on either side of z = 0. At 0 there are the
  // two faces and nothing between them.
  float depth = 1.0f;
  // How much is taken off the edges of the front and of the back, at most half
  // the depth. The shape keeps its size: the faces become smaller. Where it is
  // too thin for that, less is taken off, down to a narrow ridge.
  float bevel = 0.0f;
  // In how many steps they are rounded; 1 cuts them off straight.
  int bevelSteps = 4;
  // How far a point of an outline may be off the line between its neighbours
  // and still be left out.
  float tolerance = 0.0f;
};

// The indices of its triangles, wound out, in two lots: the faces, front and
// back, and what is between them, the bevels included. No vertex is in both.
// Those of the faces come first. Texture coordinates are lengths: on the faces
// the place seen from the front, on the sides along the outline and from the
// front to the back; the second grows downwards.
struct PH_API Solid {
  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<uint32_t> faces;
  std::vector<uint32_t> sides;
};

// What the outlines enclose, by the non-zero rule fonts go by: one inside
// another and drawn the other way round is a hole, and ones that overlap are
// one shape. The solid is closed.
//
// The faces are cut along `cuts`, for faces in several colours: none of their
// triangles lies on both sides of one. They go round as enclosed() gives them.
PH_API Solid extrude(std::span<const Outline> outlines,
                     const Settings &settings,
                     std::span<const Outline> cuts = {});

// Its mesh: the faces with the renderer's first material, and the sides with
// that of the slot `sidesSlot`.
PH_API std::shared_ptr<PhMesh3d> meshOf(const Solid &solid, uint32_t sidesSlot);

} // namespace PhMeshExtrude
