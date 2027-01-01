#pragma once

#include "core/PhRef.hpp"
#include "math/PhTransform.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhPhysicsSettingsResource.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <memory>

class PhCollisionShapeResource;
class PhPhysicsMaterialResource;
struct PhDistanceField;
struct PhHeightField;

// What a collider makes of the mesh its node shows, in place of a shape of its
// own.
enum class PhDrawnCollision : uint8_t {
  Off,
  Surface, // as it is: ground, walls, whatever stays or is carried
  Hull,    // without its hollows: what falls and rolls
};

class PH_API PhColliderComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhColliderComponent3d();
  ~PhColliderComponent3d() override;

  PhColliderComponent3d(const PhColliderComponent3d &) = delete;
  PhColliderComponent3d &operator=(const PhColliderComponent3d &) = delete;

  PhRef<PhCollisionShapeResource> shape() const;
  void setShape(PhRef<PhCollisionShapeResource> shape);

  // Goes by the Mesh beside it as it is drawn instead, as whatever changes that
  // left it: a Geometry Graph, a Displace.
  PhDrawnCollision drawnMesh() const;
  void setDrawnMesh(PhDrawnCollision way);
  // What it collides with, by either: what is drawn as of now.
  PhRef<PhCollisionShapeResource> met() const;

  PhRef<PhPhysicsMaterialResource> material() const;
  void setMaterial(PhRef<PhPhysicsMaterialResource> material);

  PhTransformf localTransform() const;
  void setLocalTransform(const PhTransformf &transform);

  // Where the shape is in the world and how it is turned, and as its scale how
  // many times as large it is there: its node's and its own (phPhysicsPlace).
  PhTransformf place() const;
  // Of the shape that much larger, what particles and smoke meet it by; null
  // for another kind of shape, and for a mesh until it is worked out.
  std::shared_ptr<const PhDistanceField>
  distanceField(const PhVector3f &size) const;
  std::shared_ptr<const PhHeightField>
  heightField(const PhVector3f &size) const;
  bool isTrigger() const;
  void setTrigger(bool trigger);

  // Distance at which contact is generated before surfaces actually touch.
  float contactMargin() const;
  void setContactMargin(float margin);

  // Backend-specific description of the collider, such as an analytic shape
  // only one engine knows. Ignored by a backend it was not written for.
  PhRef<PhPhysicsSettingsResource> settings() const;
  void setSettings(PhRef<PhPhysicsSettingsResource> settings);

  PhVector3f surfaceLinearVelocity() const;
  void setSurfaceLinearVelocity(const PhVector3f &velocity);

  PhVector3f surfaceAngularVelocity() const;
  void setSurfaceAngularVelocity(const PhVector3f &velocity);

  uint32_t layer() const;
  void setLayer(uint32_t layer);

  uint32_t mask() const;
  void setMask(uint32_t mask);

protected:
};
