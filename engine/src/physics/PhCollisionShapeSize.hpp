#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhTransform.hpp"
#include "math/PhVector.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhMesh3d;
struct PhHeightField;

// No physics engine has a scale for a collider, and nodes have one: what it
// makes of a collider's shape is said in the shape's own measures.

// Without the last digits, which are another each time it is worked out.
PH_API PhVector3f phPhysicsRounded(const PhVector3f &size);

// Where something is and how it is turned, and as its scale how many times as
// large it is along its own axes; along x below zero when it is mirrored. One
// that is turned under an uneven scale would be askew, which no shape can be:
// it stays turned as `turned`, what turns it without any scale.
PH_API PhTransformf phPhysicsPlace(const PhMatrix4f &matrix,
                                   const PhQuaternionf &turned);

// `shape` that many times as large along its own axes. What is round stays so,
// as wide as its widest; a plane has no end either way. False for a mesh and a
// ground, which have to be made: the two below.
PH_API bool phPhysicsResize(PhCollisionShapeDesc &shape,
                            const PhVector3f &size);
PH_API std::shared_ptr<const PhMesh3d> phPhysicsResized(const PhMesh3d &mesh,
                                                        const PhVector3f &size);
PH_API std::shared_ptr<const PhHeightField>
phPhysicsResized(const PhHeightField &ground, const PhVector3f &size);

// Shapes of one size, whose mesh or ground is made once for each it is made of:
// another one would be another world to a backend.
class PH_API PhCollisionShapeSize {
public:
  // All of it, and its id with it, as there may be others of that shape.
  void apply(PhCollisionShapeDesc &shape, const PhVector3f &size);
  std::shared_ptr<const PhMesh3d>
  mesh(const std::shared_ptr<const PhMesh3d> &of, const PhVector3f &size);
  std::shared_ptr<const PhHeightField>
  ground(const std::shared_ptr<const PhHeightField> &of,
         const PhVector3f &size);

private:
  PhVector3f _size{1.0f, 1.0f, 1.0f};
  std::shared_ptr<const PhMesh3d> _meshOf, _mesh;
  std::shared_ptr<const PhHeightField> _groundOf, _ground;

  void keepFor(const PhVector3f &size);
};
