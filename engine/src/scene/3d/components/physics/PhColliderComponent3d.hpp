#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhPhysicsSettingsResource.hpp"
#include "PhRef.hpp"
#include "PhTransform.hpp"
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

  PhSharedRef<PhCollisionShapeResource> getShape() const;
  void setShape(PhSharedRef<PhCollisionShapeResource> shape);

  PhSharedRef<PhPhysicsMaterialResource> getMaterial() const;
  void setMaterial(PhSharedRef<PhPhysicsMaterialResource> material);

  PhTransformf getLocalTransform() const;
  void setLocalTransform(const PhTransformf &transform);

  bool isTrigger() const;
  void setTrigger(bool trigger);

  // Distance at which contact is generated before surfaces actually touch.
  float getContactMargin() const;
  void setContactMargin(float margin);

  // Backend-specific description of the collider, such as an analytic shape
  // only one engine knows. Ignored by a backend it was not written for.
  PhSharedRef<PhPhysicsSettingsResource> getSettings() const;
  void setSettings(PhSharedRef<PhPhysicsSettingsResource> settings);

  PhVector3f getSurfaceLinearVelocity() const;
  void setSurfaceLinearVelocity(const PhVector3f &velocity);

  PhVector3f getSurfaceAngularVelocity() const;
  void setSurfaceAngularVelocity(const PhVector3f &velocity);

  uint32_t getLayer() const;
  void setLayer(uint32_t layer);

  uint32_t getMask() const;
  void setMask(uint32_t mask);

protected:
  void onLoad() override;
  void onUnload() override;
};
