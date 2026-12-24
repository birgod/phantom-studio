#pragma once

#include "core/PhMesh3d.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <span>

// Meshes as the solids they are the surface of: put together, or one taken out
// of another. What comes out is closed, and keeps the normals, colours, texture
// coordinates and materials of the surfaces it is made of.
namespace PhMeshBoolean {

using Mesh = std::shared_ptr<PhMesh3d>;

enum class Operation : uint8_t {
  Union,     // what is in any of them
  Subtract,  // what is in the first and in none of the others
  Intersect, // what is in all of them
};

struct Operand;

// A mesh made ready for it, which is most of the work: kept, it is moved and
// put together with others again and again.
//
// Holes are closed for it (PhMeshRebuild::closeHoles). One that faces in is
// taken for the space within, as a room is.
class PH_API Solid {
public:
  explicit Solid(const Mesh &mesh);
  ~Solid();
  Solid(Solid &&) noexcept;
  Solid &operator=(Solid &&) noexcept;

  // Whether there is an inside to it. Not to a sheet, to lines, or to a mesh
  // some of whose triangles face the other way.
  bool isSolid() const;
  // How many holes were closed for it.
  int holes() const;

private:
  friend PH_API Mesh combine(std::span<const Operand> operands,
                             Operation operation);
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

struct PH_API Operand {
  const Solid *solid = nullptr;
  PhMatrix4f place = PhMatrix4f::Identity();
  uint32_t slots = 0; // added to its material slots
};

// One that is no solid is left out. One that `place` makes flat holds nothing,
// so that nothing is left of an Intersect. Nothing left, or nothing to subtract
// from, is a mesh without vertices. It faces the way the first one does.
PH_API Mesh combine(std::span<const Operand> operands, Operation operation);

} // namespace PhMeshBoolean
