#include "PhPhysicsTypes.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <cmath>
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
  case PhPhysicsFeature::AxisLocks:
    return "axis locks";
  case PhPhysicsFeature::Sleeping:
    return "sleeping";
  case PhPhysicsFeature::MaterialCombine:
    return "material combination";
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
      {"AxisLocks", PhPhysicsFeature::AxisLocks},
      {"Sleeping", PhPhysicsFeature::Sleeping},
      {"MaterialCombine", PhPhysicsFeature::MaterialCombine},
  };
  for (const auto &[key, feature] : kFeatures)
    if (name == key) {
      out = feature;
      return true;
    }
  return false;
}

float phPhysicsCombineMaterialValue(float a, float b, float maximum) {
  return std::clamp(std::max(0.0f, a) * std::max(0.0f, b), 0.0f,
                    std::max(0.0f, maximum));
}

int phPhysicsSubstepCount(const PhPhysicsWorldDesc &world, double fixedDt,
                          double maximumTimestep) {
  const int requested = std::max(1, world.substeps);
  if (fixedDt <= 0.0 || maximumTimestep <= 0.0)
    return requested;
  const int needed = std::max(
      1, static_cast<int>(std::ceil(fixedDt / maximumTimestep - 1e-9)));
  return std::max(requested, needed);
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
