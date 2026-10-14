#pragma once

#include "PhApi.hpp"
#include <memory>

class PhMesh3d;
class PhMesh3dResource;

// Procedural primitive mesh generators. All meshes are centered at the
// origin (Y up, Z forward, X right: left handed, as SDL GPU is), wound
// clockwise to face out, with normals, white vertex colors and UVs that read the
// right way round from outside,
// a single sub mesh and one material slot.
//
// Two layers: makeXGeometry(...) returns bare CPU geometry (PhMesh3d) for
// parametric resources that regenerate on edit; createX(...) wraps it in a
// PhMesh3dResource for callers that just want a one-off mesh resource.
namespace PhPrimitiveMesh3d {

// Geometry builders (GPU-free CPU data).

PH_API std::shared_ptr<PhMesh3d>
makeBoxGeometry(float width = 1.0f, float height = 1.0f, float depth = 1.0f);

// XZ plane facing +Y
PH_API std::shared_ptr<PhMesh3d> makePlaneGeometry(float width = 1.0f,
                                                   float depth = 1.0f);

PH_API std::shared_ptr<PhMesh3d>
makeSphereGeometry(float radius = 0.5f, int segments = 32, int rings = 16);

PH_API std::shared_ptr<PhMesh3d> makeCylinderGeometry(float radius = 0.5f,
                                                      float height = 1.0f,
                                                      int segments = 32);

PH_API std::shared_ptr<PhMesh3d>
makeConeGeometry(float radius = 0.5f, float height = 1.0f, int segments = 32);

PH_API std::shared_ptr<PhMesh3d> makeTorusGeometry(float radius = 0.5f,
                                                   float tubeRadius = 0.15f,
                                                   int segments = 32,
                                                   int rings = 16);

// Y-aligned capsule: a cylinder of the given `height` (straight section) capped
// by two hemispheres of `radius`. Total height is height + 2*radius.
PH_API std::shared_ptr<PhMesh3d> makeCapsuleGeometry(float radius = 0.5f,
                                                     float height = 1.0f,
                                                     int segments = 32,
                                                     int rings = 8);

// Sphere with independent per-axis radii (a scaled sphere with corrected
// normals). Half-extents are (radiusX, radiusY, radiusZ).
PH_API std::shared_ptr<PhMesh3d>
makeEllipsoidGeometry(float radiusX = 0.5f, float radiusY = 0.5f,
                      float radiusZ = 0.5f, int segments = 32, int rings = 16);

// Upright quad in the XY plane facing +Z, centred at the origin: the surface a
// picture is shown on (a media player, a billboard). Distinct from the plane,
// which lies in XZ and is the ground.
//
// ⚠️ **The V axis runs down from the top of the image**, so the first row of a
// texture lands on the top edge of the quad. Get it backwards and the picture
// is upside down while everything else about it looks right, which is why
// PhQuadOrientationRenderTest reads the pixel back.
PH_API std::shared_ptr<PhMesh3d> makeQuadGeometry(float width = 1.0f,
                                                  float height = 1.0f);

// Resource wrappers.

PH_API std::shared_ptr<PhMesh3dResource>
createBox(float width = 1.0f, float height = 1.0f, float depth = 1.0f);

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

PH_API std::shared_ptr<PhMesh3dResource> createCapsule(float radius = 0.5f,
                                                       float height = 1.0f,
                                                       int segments = 32,
                                                       int rings = 8);

PH_API std::shared_ptr<PhMesh3dResource>
createEllipsoid(float radiusX = 0.5f, float radiusY = 0.5f,
                float radiusZ = 0.5f, int segments = 32, int rings = 16);

// Cached unit primitives, each fitting a 1x1x1 box centered at the origin.
// Callers scale per-instance via the node transform, so many identical shapes
// (e.g. a physics model's geoms) share one GPU mesh. Returned meshes are shared
// and must not be mutated. Scale by the desired bounding-box size: a MuJoCo
// sphere of radius r uses unitSphere() at scale 2r, a box of half-extents h
// uses unitBox() at scale 2h.
PH_API std::shared_ptr<PhMesh3dResource> unitBox();
PH_API std::shared_ptr<PhMesh3dResource> unitSphere();
PH_API std::shared_ptr<PhMesh3dResource> unitCylinder();
PH_API std::shared_ptr<PhMesh3dResource> unitPlane();

} // namespace PhPrimitiveMesh3d
