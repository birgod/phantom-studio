#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhMeshSurfaceTable.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/PhParticleHost.hpp"

class PhNode3d;

// Particles in a 3D scene (PhParticleHost). Born on the asset's shape, or on
// what another node shows: its mesh, bent as it is drawn, its point cloud, or
// the points its sensor measures now. A source texture stands upright on the
// node, a unit high.
class PH_API PhParticleComponent3d
    : public PhParticleHost<PhComponent3d, PhNode3d> {
public:
  PhParticleComponent3d();
  ~PhParticleComponent3d() override;

  bool drawsInPass(PhRender3dPass pass) const override;
  void lateUpdateContent() override;
  void prepareView3d(const PhRender3dContext &context) override;
  bool readsSceneDepth() const override;
  void render3d(const PhRender3dContext &context) override;
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

private:
  PhParticleSystem::View viewOf(const PhRender3dContext &context) const;

  PhMeshSurfaceTable _surface;
};
