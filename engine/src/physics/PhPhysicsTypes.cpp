#include "PhPhysicsTypes.hpp"
#include "PhReflection.hpp"
#include <utility>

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

bool phPhysicsFeatureFromName(const std::string &name, PhPhysicsFeature &out) {
  static const std::pair<const char *, PhPhysicsFeature> kFeatures[] = {
      {"RigidBodies", PhPhysicsFeature::RigidBodies},
      {"Joints", PhPhysicsFeature::Joints},
      {"Articulations", PhPhysicsFeature::Articulations},
      {"Triggers", PhPhysicsFeature::Triggers},
      {"Raycasts", PhPhysicsFeature::Raycasts},
      {"ContinuousCollision", PhPhysicsFeature::ContinuousCollision},
      {"Deterministic", PhPhysicsFeature::Deterministic},
      {"Actuators", PhPhysicsFeature::Actuators},
      {"Tendons", PhPhysicsFeature::Tendons},
      {"FluidDrag", PhPhysicsFeature::FluidDrag},
  };
  for (const auto &[key, feature] : kFeatures)
    if (name == key) {
      out = feature;
      return true;
    }
  return false;
}

PH_REGISTRATION {
  PhType<PhPhysicsTendonAttachment>("PhPhysicsTendonAttachment")
      .constructor<>()
      .property(
          "bodyId", [](const PhPhysicsTendonAttachment &a) { return a.bodyId; },
          [](PhPhysicsTendonAttachment &a, const std::string &v) {
            a.bodyId = v;
          })
      .property(
          "localAnchor",
          [](const PhPhysicsTendonAttachment &a) { return a.localAnchor; },
          [](PhPhysicsTendonAttachment &a, const PhVector3f &v) {
            a.localAnchor = v;
          });
}

PH_REGISTRATION {
  PhType<PhPhysicsTendonJointTerm>("PhPhysicsTendonJointTerm")
      .constructor<>()
      .property(
          "jointId",
          [](const PhPhysicsTendonJointTerm &t) { return t.jointId; },
          [](PhPhysicsTendonJointTerm &t, const std::string &v) {
            t.jointId = v;
          })
      .property(
          "coefficient",
          [](const PhPhysicsTendonJointTerm &t) { return t.coefficient; },
          [](PhPhysicsTendonJointTerm &t, float v) { t.coefficient = v; });
}
