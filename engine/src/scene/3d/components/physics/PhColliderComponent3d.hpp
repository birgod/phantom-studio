#pragma once

#include "core/PhRef.hpp"
#include "math/PhTransform.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhPhysicsSettingsResource.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

class PhCollisionShapeResource;
class PhPhysicsMaterialResource;

class PH_API PhColliderComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhColliderComponent3d();
  ~PhColliderComponent3d() override;

  PhColliderComponent3d(const PhColliderComponent3d &) = delete;
  PhColliderComponent3d &operator=(const PhColliderComponent3d &) = delete;

  PhRef<PhCollisionShapeResource> getShape() const;
  void setShape(PhRef<PhCollisionShapeResource> shape);

  PhRef<PhPhysicsMaterialResource> getMaterial() const;
  void setMaterial(PhRef<PhPhysicsMaterialResource> material);

  PhTransformf getLocalTransform() const;
  void setLocalTransform(const PhTransformf &transform);

  bool isTrigger() const;
  void setTrigger(bool trigger);

  // Distance at which contact is generated before surfaces actually touch.
  float getContactMargin() const;
  void setContactMargin(float margin);

  // Backend-specific description of the collider, such as an analytic shape
  // only one engine knows. Ignored by a backend it was not written for.
  PhRef<PhPhysicsSettingsResource> getSettings() const;
  void setSettings(PhRef<PhPhysicsSettingsResource> settings);

  PhVector3f getSurfaceLinearVelocity() const;
  void setSurfaceLinearVelocity(const PhVector3f &velocity);

  PhVector3f getSurfaceAngularVelocity() const;
  void setSurfaceAngularVelocity(const PhVector3f &velocity);

  uint32_t getLayer() const;
  void setLayer(uint32_t layer);

  uint32_t getMask() const;
  void setMask(uint32_t mask);

protected:
};
