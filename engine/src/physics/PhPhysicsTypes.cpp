#include "PhPhysicsTypes.hpp"

const char *phPhysicsFeatureName(PhPhysicsFeature feature) {
  switch (feature) {
  case PhPhysicsFeature::RigidBodies:
    return "rigid bodies";
  case PhPhysicsFeature::Joints:
    return "joints";
  case PhPhysicsFeature::Articulations:
    return "articulations";
  case PhPhysicsFeature::Triggers:
    return "triggers";
  case PhPhysicsFeature::Raycasts:
    return "raycasts";
  case PhPhysicsFeature::ContinuousCollision:
    return "continuous collision";
  case PhPhysicsFeature::Deterministic:
    return "determinism";
  case PhPhysicsFeature::Actuators:
    return "actuators";
  case PhPhysicsFeature::Tendons:
    return "tendons";
  case PhPhysicsFeature::FluidDrag:
    return "fluid drag";
  }
  return "unknown";
}
