#pragma once

#include "physics/PhPhysics2d.hpp"
#include "reflection/PhApi.hpp"
#include "scene/2d/components/PhPhysicsComponent2d.hpp"

#include <memory>
#include <vector>

/**
 * @brief A shape the 2D physics sees, in its node's frame
 *
 * Part of the body on its node or above it (PhRigidBodyComponent2d); with no
 * body above it, part of the world, which does not move. Its node's scale
 * scales it; a circle takes the mean of the two.
 *
 * Box: `size` across. Circle: `radius`. Capsule: `length` between the two
 * round ends' centres along its x, and `radius`. Polygon: `points`, convex,
 * at most 8 (more are hulled).
 */
class PH_API PhColliderComponent2d : public PhPhysicsComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhColliderComponent2d();
  ~PhColliderComponent2d() override;

  PhShape2dType shape() const;
  void setShape(PhShape2dType shape);
  PhVector2f size() const;
  void setSize(const PhVector2f &size);
  float radius() const;
  void setRadius(float radius);
  float length() const;
  void setLength(float length);
  const std::vector<PhVector2f> &points() const;
  void setPoints(std::vector<PhVector2f> points);
  PhVector2f offset() const;
  void setOffset(const PhVector2f &offset);
  // Degrees, counter-clockwise.
  float angle() const;
  void setAngle(float degrees);

  float density() const;
  void setDensity(float density);
  float friction() const;
  void setFriction(float friction);
  float restitution() const;
  void setRestitution(float restitution);
  bool isSensor() const;
  void setSensor(bool sensor);
  uint32_t layer() const;
  void setLayer(uint32_t layer);
  uint32_t mask() const;
  void setMask(uint32_t mask);

  // The shape in its node's frame, before the node's transform: what is drawn
  // and what the physics is given (through the transform). For a box, its
  // four corners; for a polygon, its points.
  std::vector<PhVector2f> outline() const;

  // Ready to be placed in a body: its shape in the frame `toBody` (node ->
  // body) takes it to.
  PhPhysics2dShape describe(const PhMatrix4f &toBody) const;

  std::optional<PhRectf> localBounds() const override;
  void drawGizmo(const PhGizmo2dContext &context) override;
};
