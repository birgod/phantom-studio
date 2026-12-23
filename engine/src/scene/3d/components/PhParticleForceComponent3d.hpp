#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhParticleSystem.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/PhParticleForceHost.hpp"

// A force on the particles of a 3D scene (PhParticleForceHost), round its node
// or along the node's up (+Y). The node's scale stretches the area and leaves
// the strength as it is.
class PH_API PhParticleForceComponent3d
    : public PhParticleForceHost<PhComponent3d> {
public:
  PhParticleForceComponent3d();
  ~PhParticleForceComponent3d() override;

  float radius() const { return _radius; }
  void setRadius(float radius);
  PhVector3f boxSize() const { return _boxSize; }
  void setBoxSize(const PhVector3f &size);

  // As it is now, its matrix to the world.
  PhParticleSystem::Force placed() const;

  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

private:
  float _radius = 2.0f;
  PhVector3f _boxSize{4.0f, 4.0f, 4.0f};
};
