#pragma once

#include "PhApi.hpp"
#include <memory>

class PhMesh3dResource;

// Procedural primitive mesh generators. All meshes are centered at the
// origin (Y up, right-handed), with normals, white vertex colors and UVs,
// a single sub mesh and one material slot.
namespace PhPrimitiveMesh3d {

PH_API std::shared_ptr<PhMesh3dResource>
createBox(float width = 1.0f, float height = 1.0f, float depth = 1.0f);

// XZ plane facing +Y
PH_API std::shared_ptr<PhMesh3dResource> createPlane(float width = 1.0f,
                                                     float depth = 1.0f);

PH_API std::shared_ptr<PhMesh3dResource>
createSphere(float radius = 0.5f, int segments = 32, int rings = 16);

PH_API std::shared_ptr<PhMesh3dResource>
createCylinder(float radius = 0.5f, float height = 1.0f, int segments = 32);

PH_API std::shared_ptr<PhMesh3dResource>
createCone(float radius = 0.5f, float height = 1.0f, int segments = 32);

PH_API std::shared_ptr<PhMesh3dResource> createTorus(float radius = 0.5f,
                                                     float tubeRadius = 0.15f,
                                                     int segments = 32,
                                                     int rings = 16);

} // namespace PhPrimitiveMesh3d
