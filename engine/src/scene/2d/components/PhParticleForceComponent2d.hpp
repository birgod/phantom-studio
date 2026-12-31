#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhParticleSystem.hpp"
#include "scene/2d/PhComponent2d.hpp"
#include "scene/PhParticleForceHost.hpp"

// A force on the Rigid Bodies of a 2D scene, as a 3D scene has them
// (PhParticleForceComponent3d): round its node, or along the node's up (+Y). A
// vortex goes against the clock. The node's scale stretches the area and leaves
// the strength as it is.
class PH_API PhParticleForceComponent2d
    : public PhParticleForceHost<PhComponent2d> {
public:
  PhParticleForceComponent2d();
  ~PhParticleForceComponent2d() override;

  float radius() const { return _radius; }
  void setRadius(float radius);
  PhVector2f boxSize() const { return _boxSize; }
  void setBoxSize(const PhVector2f &size);
  // Of a Linear area, from nothing to all of it.
  float length() const { return _length; }
  void setLength(float length);

  // As it is now, its matrix to the world.
  PhParticleSystem::Force placed() const;

  void drawGizmo(const PhGizmo2dContext &context) override;

private:
  float _radius = 2.0f;
  PhVector2f _boxSize{4.0f, 4.0f};
  float _length = 4.0f;
};
