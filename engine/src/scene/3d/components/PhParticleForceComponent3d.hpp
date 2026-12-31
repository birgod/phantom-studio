#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhDistanceField.hpp"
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
  // Of a Linear area, from nothing to all of it.
  float length() const { return _length; }
  void setLength(float length);

  // Of a Surface: how far from it it works, 0 for any distance.
  float reach() const { return force().reach; }
  void setReach(float reach);
  // Of a Field: how many times as fast as its air.
  float follow() const { return force().follow; }
  void setFollow(float follow);
  // The node whose mesh or Solid the Surface is, or whose Volume Field; its own
  // for none.
  PhRef<PhNode3d> target() const { return _target; }
  void setTarget(PhRef<PhNode3d> target);

  // As it is now, its matrix to the world.
  PhParticleSystem::Force placed() const;
  // The same with what the CPU needs of it (PhForceSampler).
  PhParticleSystem::Force placedForBodies() const;

  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

private:
  // The node it is about when it has no area of its own.
  PhNode3d *shown() const { return _target ? _target.get() : node(); }
  // What a Surface draws them to: the last one ready.
  std::shared_ptr<const PhDistanceField> field(const PhNode3d &shown) const;

  PhRef<PhNode3d> _target;
  mutable PhDistanceFieldBaker _baker;
  float _radius = 2.0f;
  PhVector3f _boxSize{4.0f, 4.0f, 4.0f};
  float _length = 4.0f;
};
