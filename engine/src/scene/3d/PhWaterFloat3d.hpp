#pragma once

#include "math/PhVector.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"

#include <vector>

class PhScene;
class PhWaterSurfaceComponent3d;

// What the water of a scene does to the bodies in it: lifts them by as much of
// each as is under, tilts them with the waves, and holds them back.
//
// A body is taken for the box round its colliders, looked at in eight places.
// How heavy it is does not matter: water lifts what is all under so many times
// as strongly as the world pulls it down (PhWaterSurfaceComponent3d::buoyancy).
class PH_API PhWaterFloat3d {
public:
  // The water loaded in each scene, to be found without looking through all of
  // its nodes.
  static void enter(const PhScene *scene,
                    const PhWaterSurfaceComponent3d *water);
  static void leave(const PhWaterSurfaceComponent3d *water);

  // The water in which anything floats now.
  explicit PhWaterFloat3d(const PhScene *scene);
  bool isAny() const { return !_waters.empty(); }

  // Adds to the pull of each dynamic body in it.
  void pull(PhPhysicsSceneSnapshot &told) const;
  // And to those of a soft body's points, which are at these places of the
  // world.
  void pull(PhPhysicsDeformableDesc &soft, const std::vector<PhVector3f> &at,
            const PhVector3f &gravity) const;

private:
  std::vector<const PhWaterSurfaceComponent3d *> _waters;
};
