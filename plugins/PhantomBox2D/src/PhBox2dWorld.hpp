#pragma once

#include <physics/PhPhysics2d.hpp>

#include <memory>

// Box2D's log and asserts into the engine's log. Box2D is linked into this
// module, so what it calls goes with it.
void phBox2dRouteMessages();

/**
 * @brief Box2D 3 as a 2D physics backend ("box2d")
 *
 * A world is one b2World, built anew from each snapshot: bodies and shapes
 * named by the ids the scene gave them (the user data is their index), joints
 * on the bodies' frames, a static body at the world's origin for joints to the
 * world. Contacts and sensor events are read after every step.
 */
class PhBox2dProvider final : public PhPhysics2dProvider {
public:
  static constexpr const char *kName = "box2d";
  std::string name() const override { return kName; }
  std::unique_ptr<PhPhysics2dWorld>
  createWorld(const PhPhysics2dWorldDesc &desc) override;
};
