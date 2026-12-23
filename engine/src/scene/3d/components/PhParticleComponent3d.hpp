#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhMeshSurfaceTable.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/PhParticleHost.hpp"

class PhNode3d;
class PhPbrMaterial3dResource;
class PhSurfaceMaterial3dResource;

// Particles in a 3D scene (PhParticleHost). Born on the asset's shape, or on
// what another node shows: its mesh, bent as it is drawn, its point cloud, or
// the points its sensor measures now. A source texture stands upright on the
// node, a unit high. Those of an asset with a mesh are copies of it, drawn as
// any other surface.
class PH_API PhParticleComponent3d
    : public PhParticleHost<PhComponent3d, PhNode3d> {
public:
  PhParticleComponent3d();
  ~PhParticleComponent3d() override;

  // Copies of a mesh cast shadows, and hide from projectors what is behind
  // them. A picture facing the camera never does.
  bool castShadows() const { return _castShadows; }
  void setCastShadows(bool cast);

  bool hasLiveContent() const override;
  bool drawsInPass(PhRender3dPass pass) const override;
  void onUpdateContent() override;
  void lateUpdateContent() override;
  void prepareView3d(const PhRender3dContext &context) override;
  bool readsSceneDepth() const override;
  void render3d(const PhRender3dContext &context) override;
  uint64_t depthSignature() const override;
  void renderDepth3d(const PhDepthRender3dContext &context) override;
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

private:
  // The mesh they are copies of, if any, and what it is made of.
  std::shared_ptr<PhMesh3dResource> mesh() const;
  std::shared_ptr<PhSurfaceMaterial3dResource> material() const;
  bool hasTrails() const;
  PhMatrix4f modelMatrix() const;
  void drawMeshes(const PhRender3dContext &context);
  PhParticleSystem::View viewOf(const PhRender3dContext &context) const;

  PhMeshSurfaceTable _surface;
  std::shared_ptr<PhPbrMaterial3dResource> _plain;
  bool _castShadows = true;
};
