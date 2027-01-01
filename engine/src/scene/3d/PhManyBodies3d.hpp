#pragma once

#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"

#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

// A component that has many bodies in the physics world, none of which is a
// node: the copies of a mesh, the parts of a figure. They are described to the
// world, and come back from it, under ids of the component's own.
class PH_API PhManyBodies3d {
public:
  // A Collider beside the component, as the scene tells of it.
  struct Part {
    PhPhysicsColliderDesc collider;
    PhCollisionShapeDesc shape;
    // Made by Copy Bodies, of the copies that are this one of those copied.
    uint32_t copied = 0;
  };
  struct Told {
    std::vector<PhPhysicsBodyDesc> bodies;
    std::vector<PhPhysicsColliderDesc> colliders;
    std::vector<PhCollisionShapeDesc> shapes;     // no two of one id
    std::vector<PhPhysicsMaterialDesc> materials; // of its own
    std::vector<PhPhysicsJointDesc> joints;
    std::vector<PhPhysicsKick> kicks;
  };
  // A body as a step began.
  struct Motion {
    bool isFree = false; // physics moves it
    PhVector3f linear{0.0f, 0.0f, 0.0f};
    PhVector3f angular{0.0f, 0.0f, 0.0f};
  };
  // What one of these bodies was struck with, and how that was before.
  struct Strike {
    const PhPhysicsHit *hit = nullptr;
    Motion other;
  };
  using Results =
      std::unordered_map<std::string_view, const PhPhysicsBodyWriteBack *>;

  virtual ~PhManyBodies3d() = default;

  // The id of the component a body belongs to; empty for one that is a node's.
  // A body's own is "<component>#<whatever the component likes but a #>".
  static std::string_view ownerOf(std::string_view bodyId) {
    const size_t mark = bodyId.rfind('#');
    return mark == std::string_view::npos ? std::string_view()
                                          : bodyId.substr(0, mark);
  }

  // Whether what the Rigid Body and the Colliders beside it say goes for its
  // bodies, and not for the node.
  virtual bool standsForNode() const { return true; }
  // Which of the scene's forces move its bodies, where standsForNode() is not.
  virtual uint32_t ownForces() const { return 0; }

  // The bodies as they are now, each like `body`, with `parts` for a shape.
  // Where standsForNode() is not, `body` is the one the node goes with, if any,
  // and there are no parts.
  virtual Told describe(const PhPhysicsBodyDesc &body,
                        std::vector<Part> parts) const = 0;
  // One of its bodies as it is now.
  virtual Motion motionOf(std::string_view bodyId) const = 0;
  // Before apply(), of the same step.
  virtual void strike(std::span<const Strike> strikes,
                      const Results &results) = 0;
  // Where a step of physics left them.
  virtual void apply(std::span<const PhPhysicsBodyWriteBack *const> bodies) = 0;
  // One is no more, and is not shown, until all start anew or it is hidden and
  // shown again. Only where standsForNode(): else the node is switched off.
  virtual void end(std::string_view /*bodyId*/) {}
  // Shows them so much of the way from the step before to the last one.
  virtual void present(float share) = 0;
};
