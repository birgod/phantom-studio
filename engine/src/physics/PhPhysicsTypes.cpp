#include "physics/PhPhysicsTypes.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <utility>

float phPhysicsActuatorControl(PhPhysicsActuatorType type, float control,
                               float controlMin, float controlMax, float gain,
                               float bias) {
  if (controlMin != controlMax)
    control = std::clamp(control, controlMin, controlMax);
  switch (type) {
  case PhPhysicsActuatorType::Muscle:
    return control;
  case PhPhysicsActuatorType::Position:
  case PhPhysicsActuatorType::Velocity:
    return gain != 0.0f ? control + bias / gain : control;
  default:
    return control + bias;
  }
}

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
  case PhPhysicsFeature::AerodynamicLift:
    return "aerodynamic lift";
  case PhPhysicsFeature::Deformables:
    return "deformables";
  case PhPhysicsFeature::TactileSensors:
    return "tactile sensors";
  case PhPhysicsFeature::SurfaceVelocity:
    return "surface velocity";
  }
  return "unknown";
}

std::vector<uint32_t>
phPhysicsDeformableSurfaceTriangles(const PhPhysicsDeformableDesc &deformable) {
  if (deformable.dimension == 2)
    return deformable.elements;
  if (deformable.dimension != 3 || deformable.elements.size() % 4 != 0)
    return {};

  struct Face {
    std::array<uint32_t, 3> oriented{};
    int count = 0;
  };
  std::map<std::array<uint32_t, 3>, Face> faces;
  const auto addFace = [&](uint32_t a, uint32_t b, uint32_t c,
                           uint32_t opposite) {
    if (a >= deformable.vertices.size() || b >= deformable.vertices.size() ||
        c >= deformable.vertices.size() ||
        opposite >= deformable.vertices.size())
      return;
    const auto &pa = deformable.vertices[a];
    if ((deformable.vertices[b] - pa)
            .cross(deformable.vertices[c] - pa)
            .dot(deformable.vertices[opposite] - pa) > 0.0f)
      std::swap(b, c);
    std::array<uint32_t, 3> key{a, b, c};
    std::sort(key.begin(), key.end());
    auto &face = faces[key];
    if (face.count == 0)
      face.oriented = {a, b, c};
    ++face.count;
  };

  for (size_t i = 0; i < deformable.elements.size(); i += 4) {
    const uint32_t a = deformable.elements[i];
    const uint32_t b = deformable.elements[i + 1];
    const uint32_t c = deformable.elements[i + 2];
    const uint32_t d = deformable.elements[i + 3];
    addFace(a, c, b, d);
    addFace(a, b, d, c);
    addFace(a, d, c, b);
    addFace(b, c, d, a);
  }

  std::vector<uint32_t> result;
  for (const auto &[_, face] : faces) {
    if (face.count != 1)
      continue;
    result.insert(result.end(), face.oriented.begin(), face.oriented.end());
  }
  return result;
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
      {"AerodynamicLift", PhPhysicsFeature::AerodynamicLift},
      {"Deformables", PhPhysicsFeature::Deformables},
      {"TactileSensors", PhPhysicsFeature::TactileSensors},
      {"SurfaceVelocity", PhPhysicsFeature::SurfaceVelocity},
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

PhPhysicsSliderCrankState phPhysicsSliderCrankState(
    const PhVector3f &crankPoint, const PhVector3f &sliderPoint,
    const PhVector3f &sliderAxisValue, float crankLength, float gear) {
  PhPhysicsSliderCrankState result;
  const PhVector3f axis = sliderAxisValue.squaredNorm() > 1e-12f
                              ? sliderAxisValue.normalized()
                              : PhVector3f(0.0f, 1.0f, 0.0f);
  const PhVector3f vector = crankPoint - sliderPoint;
  const float projection = vector.dot(axis);
  const float determinant = projection * projection +
                            crankLength * crankLength - vector.squaredNorm();
  const float root = determinant > 0.0f ? std::sqrt(determinant) : 0.0f;
  const float rawLength = projection - root;
  result.length = rawLength * gear;
  result.endpoint = sliderPoint + axis * rawLength;
  result.broken = determinant <= 0.0f;
  if (result.broken) {
    result.lengthByVector = axis * gear;
    result.lengthByAxis = vector * gear;
  } else {
    result.lengthByVector =
        (axis * (1.0f - projection / root) + vector / root) * gear;
    result.lengthByAxis = vector * (1.0f - projection / root) * gear;
  }
  return result;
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

PhPhysicsFluidForces phPhysicsFluidForces(const PhPhysicsBodyDesc &body,
                                          const PhPhysicsWorldDesc &world,
                                          const PhVector3f &semiaxesValue,
                                          const PhQuaternionf &worldRotation,
                                          const PhVector3f &linearVelocity,
                                          const PhVector3f &angularVelocity) {
  PhPhysicsFluidForces result;
  if (body.fluidModel == PhPhysicsFluidModel::Disabled)
    return result;
  const float density =
      world.fluidDensity > 0.0f ? world.fluidDensity : body.fluidDensity;
  const float viscosity =
      world.fluidViscosity > 0.0f ? world.fluidViscosity : body.fluidViscosity;
  if (density <= 0.0f && viscosity <= 0.0f)
    return result;

  constexpr float velocityEpsilon = 1.0e-6f;
  constexpr float denominatorEpsilon = 1.0e-30f;
  const PhVector3f semiaxes{std::max(semiaxesValue.x(), 1.0e-9f),
                            std::max(semiaxesValue.y(), 1.0e-9f),
                            std::max(semiaxesValue.z(), 1.0e-9f)};
  const float volume = 4.0f / 3.0f * std::numbers::pi_v<float> * semiaxes.x() *
                       semiaxes.y() * semiaxes.z();
  result.force =
      -world.gravity * density * volume * std::max(0.0f, body.buoyancyScale);

  const PhQuaternionf inverseRotation = worldRotation.conjugate();
  const PhVector3f localVelocity =
      inverseRotation * (linearVelocity - world.fluidVelocity);
  const PhVector3f localAngularVelocity = inverseRotation * angularVelocity;
  const float speed = localVelocity.norm();
  const float angularSpeed = localAngularVelocity.norm();

  if (body.fluidModel == PhPhysicsFluidModel::Drag) {
    const PhVector3f areas{4.0f * semiaxes.y() * semiaxes.z(),
                           4.0f * semiaxes.x() * semiaxes.z(),
                           4.0f * semiaxes.x() * semiaxes.y()};
    if (speed > velocityEpsilon) {
      const PhVector3f direction = localVelocity / speed;
      const float projectedArea = std::abs(direction.x()) * areas.x() +
                                  std::abs(direction.y()) * areas.y() +
                                  std::abs(direction.z()) * areas.z();
      PhVector3f localForce = -0.5f * density * std::max(0.0f, body.bluntDrag) *
                              projectedArea * speed * localVelocity;
      const float radius = semiaxes.maxCoeff();
      localForce -=
          6.0f * std::numbers::pi_v<float> * viscosity * radius * localVelocity;
      result.force += worldRotation * localForce;
    }
    if (angularSpeed > velocityEpsilon) {
      const float area = areas.maxCoeff();
      const float radius = semiaxes.maxCoeff();
      const PhVector3f localTorque =
          -0.5f * density * std::max(0.0f, body.angularDrag) * area * radius *
          radius * radius * angularSpeed * localAngularVelocity;
      result.torque = worldRotation * localTorque;
    }
    return result;
  }

  const float maximumAxis = semiaxes.maxCoeff();
  const float minimumAxis = semiaxes.minCoeff();
  const float middleAxis = semiaxes.sum() - maximumAxis - minimumAxis;
  const float maximumArea =
      std::numbers::pi_v<float> * maximumAxis * middleAxis;
  const PhVector3f crossSections{semiaxes.y() * semiaxes.z(),
                                 semiaxes.z() * semiaxes.x(),
                                 semiaxes.x() * semiaxes.y()};
  const PhVector3f crossSectionSquared{crossSections.x() * crossSections.x(),
                                       crossSections.y() * crossSections.y(),
                                       crossSections.z() * crossSections.z()};
  const PhVector3f velocitySquared{localVelocity.x() * localVelocity.x(),
                                   localVelocity.y() * localVelocity.y(),
                                   localVelocity.z() * localVelocity.z()};
  const float projectionDenominator =
      crossSectionSquared.x() * crossSectionSquared.x() * velocitySquared.x() +
      crossSectionSquared.y() * crossSectionSquared.y() * velocitySquared.y() +
      crossSectionSquared.z() * crossSectionSquared.z() * velocitySquared.z();
  const float projectionNumerator =
      crossSectionSquared.x() * velocitySquared.x() +
      crossSectionSquared.y() * velocitySquared.y() +
      crossSectionSquared.z() * velocitySquared.z();
  const float projectedArea =
      std::numbers::pi_v<float> *
      std::sqrt(projectionDenominator /
                std::max(denominatorEpsilon, projectionNumerator));

  PhVector3f localForce = PhVector3f::Zero();
  if (speed > velocityEpsilon) {
    const PhVector3f normal{crossSectionSquared.x() * localVelocity.x(),
                            crossSectionSquared.y() * localVelocity.y(),
                            crossSectionSquared.z() * localVelocity.z()};
    const float cosine =
        projectionNumerator /
        std::max(denominatorEpsilon, speed * projectionDenominator);
    const PhVector3f kuttaCirculation = std::max(0.0f, body.kuttaLift) *
                                        density * cosine * projectedArea *
                                        normal.cross(localVelocity);
    const PhVector3f kuttaForce = kuttaCirculation.cross(localVelocity);
    const PhVector3f magnusForce = std::max(0.0f, body.magnusLift) * density *
                                   volume *
                                   localAngularVelocity.cross(localVelocity);
    const float equivalentSphereDiameter = 2.0f / 3.0f * semiaxes.sum();
    const float viscousCoefficient =
        3.0f * std::numbers::pi_v<float> * equivalentSphereDiameter;
    const float dragCoefficient =
        viscosity * viscousCoefficient +
        density * speed *
            (projectedArea * std::max(0.0f, body.bluntDrag) +
             std::max(0.0f, body.slenderDrag) * (maximumArea - projectedArea));
    localForce = magnusForce + kuttaForce - dragCoefficient * localVelocity;
  }

  PhVector3f localTorque = PhVector3f::Zero();
  if (angularSpeed > velocityEpsilon) {
    const auto fourthPower = [](float value) {
      const float squared = value * value;
      return squared * squared;
    };
    const float maximumMoment = 8.0f / 15.0f * std::numbers::pi_v<float> *
                                middleAxis * fourthPower(maximumAxis);
    PhVector3f moments;
    for (int axis = 0; axis < 3; ++axis) {
      const float a = semiaxes[axis];
      const float b = semiaxes[(axis + 1) % 3];
      const float c = semiaxes[(axis + 2) % 3];
      const float ownMoment = 8.0f / 15.0f * std::numbers::pi_v<float> * a *
                              fourthPower(std::max(b, c));
      moments[axis] =
          localAngularVelocity[axis] *
          (std::max(0.0f, body.angularDrag) * ownMoment +
           std::max(0.0f, body.slenderDrag) * (maximumMoment - ownMoment));
    }
    const float equivalentSphereDiameter = 2.0f / 3.0f * semiaxes.sum();
    const float viscousCoefficient =
        std::numbers::pi_v<float> * equivalentSphereDiameter *
        equivalentSphereDiameter * equivalentSphereDiameter;
    const float dragCoefficient =
        viscosity * viscousCoefficient + density * moments.norm();
    localTorque = -dragCoefficient * localAngularVelocity;
  }
  result.force += worldRotation * localForce;
  result.torque = worldRotation * localTorque;
  return result;
}

std::vector<float>
phPhysicsSampleTactile(const PhPhysicsTactileSensorDesc &sensor,
                       const PhTransformf &bodyWorldTransform,
                       const std::vector<PhPhysicsContactEvent> &contacts) {
  const size_t count = sensor.positions.size();
  std::vector<float> values(3 * count, 0.0f);
  if (count == 0)
    return values;

  PhVector3f minimum = sensor.positions.front();
  PhVector3f maximum = minimum;
  for (const auto &position : sensor.positions)
    for (int axis = 0; axis < 3; ++axis) {
      minimum[axis] = std::min(minimum[axis], position[axis]);
      maximum[axis] = std::max(maximum[axis], position[axis]);
    }
  const float spacing = std::max((maximum - minimum).norm() /
                                     std::sqrt(static_cast<float>(count)),
                                 1.0e-4f);
  const float radius = 2.5f * spacing;
  const float radius2 = radius * radius;
  const PhMatrix4f sensorWorld =
      bodyWorldTransform.toMatrix() * sensor.localTransform.toMatrix();

  std::vector<PhVector3f> worldPositions;
  worldPositions.reserve(count);
  for (const auto &position : sensor.positions) {
    const PhVector4f world(sensorWorld * PhVector4f(position.x(), position.y(),
                                                    position.z(), 1.0f));
    worldPositions.emplace_back(world.x(), world.y(), world.z());
  }

  for (const auto &contact : contacts) {
    if (contact.bodyA != sensor.bodyId && contact.bodyB != sensor.bodyId)
      continue;
    const float penetration = std::max(0.0f, contact.penetration);
    const float pressureFromDepth =
        penetration / std::max(0.05f + penetration, 1.0e-6f);
    const float impulse = std::max(0.0f, contact.impulse);
    const float pressureFromImpulse = impulse / (1.0f + impulse);
    // A persistent manifold can report exactly zero penetration after the
    // solver separates the shapes, while the resting contact still carries a
    // tactile load. Keep the contact observable even when the backend does not
    // expose its constraint impulse.
    const float pressure =
        std::max({pressureFromDepth, pressureFromImpulse, 1.0e-4f});

    size_t nearest = 0;
    float nearestDistance2 =
        (worldPositions.front() - contact.point).squaredNorm();
    bool distributed = false;
    for (size_t taxel = 0; taxel < count; ++taxel) {
      const float distance2 =
          (worldPositions[taxel] - contact.point).squaredNorm();
      if (distance2 < nearestDistance2) {
        nearest = taxel;
        nearestDistance2 = distance2;
      }
      if (distance2 > radius2)
        continue;
      const float weight = std::max(0.0f, 1.0f - std::sqrt(distance2) / radius);
      values[taxel] -= pressure * weight;
      distributed = true;
    }
    if (!distributed)
      values[nearest] -= pressure;
  }
  return values;
}

PH_REGISTRATION {
  PhType<PhPhysicsSliderCrankDesc>("PhysicsSliderCrankDesc")
      .module("Physics")
      .constructor<>()
      .property("crankBodyId", &PhPhysicsSliderCrankDesc::crankBodyId)
      .property("sliderBodyId", &PhPhysicsSliderCrankDesc::sliderBodyId)
      .property("crankLocalAnchor", &PhPhysicsSliderCrankDesc::crankLocalAnchor)
      .property("sliderLocalAnchor",
                &PhPhysicsSliderCrankDesc::sliderLocalAnchor)
      .property("sliderLocalAxis", &PhPhysicsSliderCrankDesc::sliderLocalAxis)
      .property("crankLength", &PhPhysicsSliderCrankDesc::crankLength);

  PhType<PhPhysicsMuscleDesc>("PhysicsMuscleDesc")
      .module("Physics")
      .constructor<>()
      .property("lengthRangeMin", &PhPhysicsMuscleDesc::lengthRangeMin)
      .property("lengthRangeMax", &PhPhysicsMuscleDesc::lengthRangeMax)
      .property("operatingRangeMin", &PhPhysicsMuscleDesc::operatingRangeMin)
      .property("operatingRangeMax", &PhPhysicsMuscleDesc::operatingRangeMax)
      .property("peakForce", &PhPhysicsMuscleDesc::peakForce)
      .property("normalizedLengthMin",
                &PhPhysicsMuscleDesc::normalizedLengthMin)
      .property("normalizedLengthMax",
                &PhPhysicsMuscleDesc::normalizedLengthMax)
      .property("normalizedVelocityMax",
                &PhPhysicsMuscleDesc::normalizedVelocityMax)
      .property("passiveForceMax", &PhPhysicsMuscleDesc::passiveForceMax)
      .property("activeForceMax", &PhPhysicsMuscleDesc::activeForceMax)
      .property("activationTimeConstant",
                &PhPhysicsMuscleDesc::activationTimeConstant)
      .property("deactivationTimeConstant",
                &PhPhysicsMuscleDesc::deactivationTimeConstant)
      .property("smoothingWidth", &PhPhysicsMuscleDesc::smoothingWidth);

  PhEnum<PhPhysicsTendonAttachmentType>("PhysicsTendonAttachmentType")
      .module("Physics")
      .value("Point", PhPhysicsTendonAttachmentType::Point)
      .value("GeometryWrap", PhPhysicsTendonAttachmentType::GeometryWrap)
      .value("Spool", PhPhysicsTendonAttachmentType::Spool);

  PhEnum<PhPhysicsTendonTensionReference>("PhysicsTendonTensionReference")
      .module("Physics")
      .value("Mean", PhPhysicsTendonTensionReference::Mean)
      .value("First", PhPhysicsTendonTensionReference::First)
      .value("Last", PhPhysicsTendonTensionReference::Last);

  PhType<PhPhysicsTendonAttachment>("PhysicsTendonAttachment")
      .module("Physics")
      .constructor<>()
      .property("type", &PhPhysicsTendonAttachment::type)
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
          })
      .property(
          "localExitAnchor",
          [](const PhPhysicsTendonAttachment &a) { return a.localExitAnchor; },
          [](PhPhysicsTendonAttachment &a, const PhVector3f &v) {
            a.localExitAnchor = v;
          })
      .property(
          "colliderId",
          [](const PhPhysicsTendonAttachment &a) { return a.colliderId; },
          [](PhPhysicsTendonAttachment &a, const std::string &v) {
            a.colliderId = v;
          })
      .property(
          "sideBodyId",
          [](const PhPhysicsTendonAttachment &a) { return a.sideBodyId; },
          [](PhPhysicsTendonAttachment &a, const std::string &v) {
            a.sideBodyId = v;
          })
      .property(
          "sideLocalAnchor",
          [](const PhPhysicsTendonAttachment &a) { return a.sideLocalAnchor; },
          [](PhPhysicsTendonAttachment &a, const PhVector3f &v) {
            a.sideLocalAnchor = v;
          })
      .property(
          "wrappingActive",
          [](const PhPhysicsTendonAttachment &a) { return a.wrappingActive; },
          [](PhPhysicsTendonAttachment &a, bool v) { a.wrappingActive = v; })
      .property(
          "turns", [](const PhPhysicsTendonAttachment &a) { return a.turns; },
          [](PhPhysicsTendonAttachment &a, float v) { a.turns = v; })
      .property(
          "capstanFriction",
          [](const PhPhysicsTendonAttachment &a) { return a.capstanFriction; },
          [](PhPhysicsTendonAttachment &a, float v) { a.capstanFriction = v; })
      .property(
          "pulleyDivisor",
          [](const PhPhysicsTendonAttachment &a) { return a.pulleyDivisor; },
          [](PhPhysicsTendonAttachment &a, float v) { a.pulleyDivisor = v; });
}

PH_REGISTRATION {
  PhType<PhPhysicsTendonJointTerm>("PhysicsTendonJointTerm")
      .module("Physics")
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

PH_REGISTRATION {
  PhType<PhPhysicsDeformablePin>("PhysicsDeformablePin")
      .module("Physics")
      .constructor<>()
      .property(
          "vertex", [](const PhPhysicsDeformablePin &p) { return p.vertex; },
          [](PhPhysicsDeformablePin &p, uint32_t v) { p.vertex = v; })
      .property(
          "bodyId", [](const PhPhysicsDeformablePin &p) { return p.bodyId; },
          [](PhPhysicsDeformablePin &p, const std::string &v) { p.bodyId = v; })
      .property(
          "localAnchor",
          [](const PhPhysicsDeformablePin &p) { return p.localAnchor; },
          [](PhPhysicsDeformablePin &p, const PhVector3f &v) {
            p.localAnchor = v;
          });
}

PH_REGISTRATION {
  PhType<PhPhysicsDeformableControlPin>("PhysicsDeformableControlPin")
      .module("Physics")
      .constructor<>()
      .property(
          "controlPoint",
          [](const PhPhysicsDeformableControlPin &p) { return p.controlPoint; },
          [](PhPhysicsDeformableControlPin &p, uint32_t v) {
            p.controlPoint = v;
          })
      .property(
          "bodyId",
          [](const PhPhysicsDeformableControlPin &p) { return p.bodyId; },
          [](PhPhysicsDeformableControlPin &p, const std::string &v) {
            p.bodyId = v;
          });
}
