#include "PhMujocoWorld.hpp"

#include <core/PhLog.hpp>
#include <core/PhMesh3d.hpp>
#include <os/PhEnvironment.hpp>
#include <physics/PhPhysicsBodyChanges.hpp>
#include <render/PhHeightField.hpp>
#include "PhMujocoContactSettingsResource.hpp"
#include "PhMujocoImporter.hpp"
#include "PhMujocoPluginSettingsResource.hpp"
#include "PhMujocoSettingsResource.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iomanip>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <mujoco/mujoco.h>

namespace {

// Moved by interpolation nodes rather than by its own vertices.
bool isInterpolated(const PhPhysicsDeformableDesc &deformable) {
  return deformable.dof == PhPhysicsDeformableDof::Trilinear ||
         deformable.dof == PhPhysicsDeformableDof::Quadratic;
}

// An interpolated surface: its nodes are a cage wrapped around it, with none
// inside.
bool isInterpolatedShell(const PhPhysicsDeformableDesc &deformable) {
  return isInterpolated(deformable) &&
         deformable.elastic2d != PhPhysicsDeformableElastic2d::None;
}

// Whether the flex contacts through MuJoCo's IPC mode. MuJoCo refuses to
// compile one of a kind the mode does not handle.
bool contactsThroughIpc(const PhPhysicsDeformableDesc &deformable) {
  if (!deformable.intersectionFreeContact)
    return false;
  switch (deformable.dimension) {
  case 1:
    return deformable.radius > 0.0f && !isInterpolated(deformable) &&
           deformable.section == PhPhysicsDeformableSection::Circle;
  case 2:
    return true;
  default:
    return isInterpolated(deformable);
  }
}

bool usesIpc(const PhPhysicsSceneSnapshot &snapshot) {
  if (snapshot.deformables.empty())
    return false;
  const auto *settings = dynamic_cast<const PhMujocoSettingsResource *>(
      snapshot.world.settings.get());
  return (settings && (settings->enableFlags() & mjENBL_IPC)) ||
         std::ranges::any_of(snapshot.deformables, contactsThroughIpc);
}

// Whether MuJoCo refuses this scene under implicit / implicitfast. It
// integrates an elastic flex through the effective metric, which only the
// discrete integrator has. A flex held together by edge or strain equalities
// alone carries no such stiffness. A rod bends through the metric too: since
// MuJoCo 4 an elastic 1D flex is refused under those two as well.
bool flexesNeedDiscrete(const PhPhysicsSceneSnapshot &snapshot) {
  return std::ranges::any_of(snapshot.deformables, [](const auto &deformable) {
    if (deformable.young <= 0.0f)
      return false;
    return deformable.dimension == 1 || isInterpolatedShell(deformable) ||
           deformable.equality != PhPhysicsDeformableEquality::Strain;
  });
}

// The integrator a world runs with: the one its MuJoCo settings name, else
// Euler, or implicit when ambient fluid makes the model stiff at interactive
// rates.
//
// Where the flexes need discrete, implicit and implicitfast give way to it:
// MuJoCo refuses the model at compile time or raises a fatal error from
// mj_step, which takes the whole process down, and discrete is what those two
// became for flexes. IPC contact is a mode of discrete, so there every other
// integrator does.
int resolveIntegrator(const PhPhysicsSceneSnapshot &snapshot) {
  if (usesIpc(snapshot))
    return mjINT_DISCRETE;
  const auto &desc = snapshot.world;
  const auto *settings =
      dynamic_cast<const PhMujocoSettingsResource *>(desc.settings.get());
  int integrator = mjINT_EULER;
  if (settings)
    integrator = settings->integrator();
  // Nobody chose one: Euler does not hold cloth together.
  else if (flexesNeedDiscrete(snapshot))
    integrator = mjINT_DISCRETE;
  else if (desc.fluidDensity > 0.0f || desc.fluidViscosity > 0.0f)
    integrator = mjINT_IMPLICIT;
  if ((integrator == mjINT_IMPLICIT || integrator == mjINT_IMPLICITFAST) &&
      flexesNeedDiscrete(snapshot))
    integrator = mjINT_DISCRETE;
  return integrator;
}

// IPC contact has no dual solver: PGS gives way to the default.
int resolveSolver(const PhMujocoSettingsResource &settings,
                  const PhPhysicsSceneSnapshot &snapshot) {
  const int solver = settings.solver();
  return solver == mjSOL_PGS && usesIpc(snapshot) ? mjSOL_NEWTON : solver;
}

// Solver tuning the world was given, if it is ours. Settings from another
// backend (or none) leave MuJoCo's own defaults in place.
void applySettings(mjModel &model, const PhPhysicsSceneSnapshot &snapshot) {
  const auto &desc = snapshot.world;
  model.opt.integrator = resolveIntegrator(snapshot);
  const auto *settings =
      dynamic_cast<const PhMujocoSettingsResource *>(desc.settings.get());
  if (!settings)
    return;
  model.opt.solver = resolveSolver(*settings, snapshot);
  model.opt.cone = settings->cone();
  model.opt.fricmix = settings->frictionMix();
  model.opt.solmix = settings->solverMix();
  model.opt.impratio = settings->impedanceRatio();
  model.opt.iterations = settings->iterations();
  model.opt.tolerance = settings->tolerance();
  model.opt.timestep = settings->timestep();
  model.opt.noslip_iterations = settings->noslipIterations();
  model.opt.sdf_iterations = settings->sdfIterations();
  model.opt.disableflags = settings->disableFlags();
  model.opt.enableflags = settings->enableFlags();
  // What IPC contact cannot run beside is a fatal error from mj_step, like the
  // integrator above.
  if (usesIpc(snapshot)) {
    model.opt.enableflags &= ~(mjENBL_FWDINV | mjENBL_SLEEP);
    if (!(model.opt.enableflags & mjENBL_PRIMALNOSLIP))
      model.opt.noslip_iterations = 0;
  }
}

// solref / solimp of a constraint that carries our own settings, under the
// names its element gives them. Without them MuJoCo's defaults stay in place.
std::string constraintSolver(const PhPhysicsSettingsResource *resource,
                             const char *suffix = "") {
  const auto *settings =
      dynamic_cast<const PhMujocoConstraintSettingsResource *>(resource);
  if (!settings)
    return {};
  std::ostringstream xml;
  xml << std::setprecision(9) << " solref" << suffix << "=\""
      << settings->timeConstant() << ' ' << settings->dampingRatio()
      << "\" solimp" << suffix << "=\"" << settings->minImpedance() << ' '
      << settings->maxImpedance() << ' ' << settings->impedanceWidth() << ' '
      << settings->impedanceMidpoint() << ' ' << settings->impedancePower()
      << "\"";
  return xml.str();
}

// A joint or a tendon states the solver of its limits.
std::string limitSolver(const PhPhysicsSettingsResource *resource) {
  return constraintSolver(resource, "limit");
}

std::string frictionSolver(const PhPhysicsSettingsResource *resource) {
  return constraintSolver(resource, "friction");
}

// Whether the deformable rests in another shape than it starts in. The nodes
// of an interpolated one are not its vertices, so it has no such shape here.
bool startsDeformed(const PhPhysicsDeformableDesc &deformable) {
  return !deformable.restVertices.empty() &&
         deformable.restVertices.size() == deformable.vertices.size() &&
         deformable.dof == PhPhysicsDeformableDof::Vertex && !deformable.planar;
}

// What MuJoCo no longer compiles, said the way it does: a world it refuses has
// nothing in it.
void fitDeformable(PhPhysicsDeformableDesc &deformable) {
  if (isInterpolatedShell(deformable)) {
    // A cage is piecewise linear. Twice the cells give a trilinear flex the
    // nodes of the quadratic one, so its control pins name the same ones.
    if (deformable.dof == PhPhysicsDeformableDof::Quadratic) {
      deformable.dof = PhPhysicsDeformableDof::Trilinear;
      deformable.cellCount *= 2;
    }
    // The strain equality of a shell became its stretching elasticity.
    if (deformable.equality == PhPhysicsDeformableEquality::Strain) {
      deformable.equality = PhPhysicsDeformableEquality::None;
      deformable.elastic2d = PhPhysicsDeformableElastic2d::Both;
    }
  }
  if (deformable.intersectionFreeContact && !contactsThroughIpc(deformable)) {
    PH_LOG_WARN("MuJoCo world: deformable '{}' falls back to ordinary contact: "
                "intersection-free contact takes a round rod, a surface or an "
                "interpolated volume",
                deformable.nodeId);
    deformable.intersectionFreeContact = false;
  }
  // The axes a membrane shears along are the grid of an interpolated flex, but
  // the texture coordinates of any other, which the description lacks.
  const bool stretches =
      deformable.elastic2d == PhPhysicsDeformableElastic2d::Stretch ||
      deformable.elastic2d == PhPhysicsDeformableElastic2d::Both;
  if (deformable.shear > 0.0f && deformable.dimension >= 2 && stretches &&
      (!isInterpolated(deformable) || deformable.yieldStrain.x() > 0.0f)) {
    PH_LOG_WARN("MuJoCo world: deformable '{}' drops its shear modulus, which "
                "a surface takes only when interpolated and without a "
                "stretching yield",
                deformable.nodeId);
    deformable.shear = 0.0f;
  }
}

// Capstan friction MuJoCo would refuse, and the world with it, is left out:
// the tendon then slides freely.
void fitTendon(PhPhysicsTendonDesc &tendon,
               const std::vector<PhPhysicsActuatorDesc> &actuators) {
  auto &attachments = tendon.attachments;
  const auto rubs = [](const auto &attachment) {
    return attachment.capstanFriction > 0.0f;
  };
  if (std::ranges::none_of(attachments, rubs))
    return;
  const char *problem = nullptr;
  if (tendon.stiffness <= 0.0f &&
      std::ranges::none_of(actuators, [&](const auto &actuator) {
        return actuator.target == PhPhysicsActuatorTarget::Tendon &&
               actuator.targetId == tendon.tendonId;
      }))
    problem = "it needs stiffness or an actuator to set its tension";
  else if (std::ranges::any_of(attachments, [](const auto &attachment) {
             return attachment.pulleyDivisor > 0.0f;
           }))
    problem = "its path has a pulley";
  else if (rubs(attachments.front()) || rubs(attachments.back()))
    problem = "an end of its path has no bend";
  else if (std::ranges::any_of(attachments, [&](const auto &attachment) {
             return rubs(attachment) &&
                    attachment.type == PhPhysicsTendonAttachmentType::Spool;
           }))
    problem = "a spool holds the tendon already";
  else if (std::ranges::count_if(attachments, rubs) > mjMAXCAPBEND)
    problem = "it has too many bends with friction";
  if (!problem)
    return;
  PH_LOG_WARN("MuJoCo world: tendon '{}' drops its capstan friction: {}",
              tendon.tendonId, problem);
  for (auto &attachment : attachments)
    attachment.capstanFriction = 0.0f;
}

bool isSoftPin(const PhPhysicsDeformableDesc &deformable, uint32_t vertex) {
  return std::ranges::binary_search(deformable.softPins, vertex);
}

bool isSoftControlPin(const PhPhysicsDeformableDesc &deformable,
                      uint32_t controlPoint) {
  return std::ranges::binary_search(deformable.softControlPins, controlPoint);
}

// The solver of the equality that holds a soft pin.
std::string softPinSolver(const PhPhysicsDeformableDesc &deformable) {
  std::ostringstream xml;
  xml << std::setprecision(9) << " solref=\"" << deformable.softPinSolref[0]
      << ' ' << deformable.softPinSolref[1] << "\" solimp=\"";
  for (size_t i = 0; i < deformable.softPinSolimp.size(); ++i)
    xml << (i ? " " : "") << deformable.softPinSolimp[i];
  xml << '"';
  return xml.str();
}

// The MuJoCo plugin instance a description rides, if it rides one.
const PhMujocoPluginSettingsResource *
pluginOf(const std::shared_ptr<PhPhysicsSettingsResource> &settings) {
  const auto *plugin =
      dynamic_cast<const PhMujocoPluginSettingsResource *>(settings.get());
  return plugin && !plugin->plugin().empty() ? plugin : nullptr;
}

// A joint or tendon servo's gains and force range are numbers MuJoCo reads
// every step (gainprm, biasprm, forcerange), so they are set on the compiled
// model rather than compiled in: a servo let go (gain 0, a robot's Damp) and
// taken up again need not compile the model. A plugin's control law, a
// muscle and the other transmissions keep theirs in the model.
bool setsGainsAtRuntime(const PhPhysicsActuatorDesc &actuator) {
  return (actuator.type == PhPhysicsActuatorType::Position ||
          actuator.type == PhPhysicsActuatorType::Velocity) &&
         (actuator.target == PhPhysicsActuatorTarget::Joint ||
          actuator.target == PhPhysicsActuatorTarget::Tendon) &&
         !pluginOf(actuator.settings);
}

// <position> and <velocity> have no word for a constant force; an actuator
// that exerts one is written in the general form they stand for.
bool needsGeneralForm(const PhPhysicsActuatorDesc &actuator) {
  return actuator.bias != 0.0f &&
         actuator.type != PhPhysicsActuatorType::Muscle;
}

std::string generalControlLaw(const PhPhysicsActuatorDesc &actuator) {
  float gain = 1.0f;
  float kp = 0.0f;
  float kv = 0.0f;
  if (actuator.type == PhPhysicsActuatorType::Position) {
    gain = kp = actuator.gain;
    kv = actuator.damping;
  } else if (actuator.type == PhPhysicsActuatorType::Velocity) {
    gain = kv = actuator.gain;
  }
  std::ostringstream xml;
  xml << std::setprecision(9) << " gainprm=\"" << gain
      << "\" biastype=\"affine\" biasprm=\"" << actuator.bias << ' ' << -kp
      << ' ' << -kv << '"';
  return xml.str();
}

std::string forceRange(const PhPhysicsActuatorDesc &actuator) {
  if (actuator.forceMin == actuator.forceMax)
    return {};
  std::ostringstream xml;
  xml << std::setprecision(9) << " forcerange=\"" << actuator.forceMin << ' '
      << actuator.forceMax << "\" forcelimited=\"true\"";
  return xml.str();
}

// Whether a vertex is held where it is with no freedom of its own: welded to
// a body or to the world, rather than pulled back by an equality.
const PhPhysicsDeformablePin *
weldedPin(const PhPhysicsDeformableDesc &deformable, uint32_t vertex) {
  if (isSoftPin(deformable, vertex))
    return nullptr;
  for (const auto &pin : deformable.pins)
    if (pin.vertex == vertex)
      return &pin;
  return nullptr;
}

bool weldedToWorld(const PhPhysicsDeformableDesc &deformable, uint32_t vertex) {
  return !isSoftPin(deformable, vertex) &&
         std::ranges::find(deformable.fixedVertices, vertex) !=
             deformable.fixedVertices.end();
}

// <flexcomp> generates the vertex bodies and can weld vertices only to the
// body it sits in. A flex whose vertices are welded to several bodies is beyond
// it: that one is written the long way, a body per free vertex and a <flex>
// naming a body for every vertex. ⚠️ Vertices are not damped on their own:
// MuJoCo 4.2 refuses a model where a free one is.
bool needsVertexBodies(const PhPhysicsDeformableDesc &deformable) {
  if (deformable.dof != PhPhysicsDeformableDof::Vertex || deformable.planar ||
      !deformable.controlPins.empty() ||
      (deformable.equality != PhPhysicsDeformableEquality::None &&
       deformable.equality != PhPhysicsDeformableEquality::Edge))
    return false;
  const std::string *host = nullptr;
  for (const auto &pin : deformable.pins) {
    if (isSoftPin(deformable, pin.vertex))
      continue;
    if (host && pin.bodyId != *host)
      return true;
    host = &pin.bodyId;
  }
  return false;
}

bool hasFluidEllipsoid(const PhPhysicsBodyDesc &body) {
  return body.fluidModel != PhPhysicsFluidModel::Disabled &&
         body.fluidSemiAxes.squaredNorm() > 0.0f;
}

// fluidshape and fluidcoef of a geom the medium acts on.
std::string fluidShape(const PhPhysicsBodyDesc &body) {
  if (body.fluidModel == PhPhysicsFluidModel::Disabled)
    return {};
  const bool aerodynamic = body.fluidModel == PhPhysicsFluidModel::Aerodynamic;
  std::ostringstream xml;
  xml << std::setprecision(9) << " fluidshape=\"ellipsoid\" fluidcoef=\""
      << std::max(0.0f, body.bluntDrag) << ' '
      << std::max(0.0f, body.slenderDrag) << ' '
      << std::max(0.0f, body.angularDrag) << ' '
      << std::max(0.0f, aerodynamic ? body.kuttaLift : 0.0f) << ' '
      << std::max(0.0f, aerodynamic ? body.magnusLift : 0.0f) << "\"";
  return xml.str();
}

std::string tendonSpring(const PhPhysicsTendonDesc &tendon) {
  std::ostringstream xml;
  xml << std::setprecision(9);
  if (tendon.stiffness > 0.0f)
    xml << " stiffness=\"" << tendon.stiffness << "\" springlength=\""
        << tendon.springMinLength << ' ' << tendon.springMaxLength << "\"";
  if (tendon.damping > 0.0f)
    xml << " damping=\"" << tendon.damping << "\"";
  if (tendon.springYield > 0.0f)
    xml << " springyield=\"" << tendon.springYield << "\"";
  xml << limitSolver(tendon.settings.get());
  return xml.str();
}

const char *tensionReferenceName(PhPhysicsTendonTensionReference reference) {
  switch (reference) {
  case PhPhysicsTendonTensionReference::First:
    return "first";
  case PhPhysicsTendonTensionReference::Last:
    return "last";
  default:
    return "mean";
  }
}

std::string capstanFriction(const PhPhysicsTendonAttachment &attachment) {
  if (attachment.capstanFriction <= 0.0f)
    return {};
  std::ostringstream xml;
  xml << std::setprecision(9) << " capstan=\"" << attachment.capstanFriction
      << "\"";
  return xml.str();
}

double maximumTimestep(const PhPhysicsWorldDesc &desc) {
  const auto *settings =
      dynamic_cast<const PhMujocoSettingsResource *>(desc.settings.get());
  return settings ? settings->timestep() : 0.002;
}

int threadCount(const PhPhysicsWorldDesc &desc, const mjModel &model) {
  const auto *settings =
      dynamic_cast<const PhMujocoSettingsResource *>(desc.settings.get());
  if (settings && settings->threadCount() > 0)
    return settings->threadCount();
  const unsigned hardwareThreads = std::thread::hardware_concurrency();
  if (hardwareThreads < 3 || (model.nv < 512 && model.ngeom < 512))
    return 1;
  // MuJoCo's own 100-humanoid benchmark is fastest with two pool threads on
  // typical desktop CPUs; larger pools lose time to synchronization.
  return 2;
}

constexpr const char *cModelName = "phantom_mujoco";
constexpr const char *cXmlName = "phantom_mujoco.xml";

template <typename T>
void appendTopologyValue(std::string &out, const T &value) {
  static_assert(std::is_trivially_copyable_v<T>);
  out.append(reinterpret_cast<const char *>(&value), sizeof(value));
}

void appendTopologyString(std::string &out, const std::string &value) {
  appendTopologyValue(out, value.size());
  out.append(value);
}

void appendTopologyVector(std::string &out, const PhVector3f &value) {
  for (int axis = 0; axis < 3; ++axis)
    appendTopologyValue(out, value[axis]);
}

void appendTopologyRotation(std::string &out, const PhQuaternionf &value) {
  appendTopologyValue(out, value.w());
  appendTopologyValue(out, value.x());
  appendTopologyValue(out, value.y());
  appendTopologyValue(out, value.z());
}

void appendTopologyPlugin(
    std::string &out,
    const std::shared_ptr<PhPhysicsSettingsResource> &settings) {
  const auto *plugin = pluginOf(settings);
  appendTopologyValue(out, reinterpret_cast<uintptr_t>(plugin));
  if (!plugin)
    return;
  appendTopologyString(out, plugin->plugin());
  for (const auto &[key, value] : plugin->config()) {
    appendTopologyString(out, key);
    appendTopologyString(out, value);
  }
  appendTopologyValue(out, plugin->activations());
}

// How large the shapes are, and where on the bodies: see changeShapes().
std::string shapesOf(const PhPhysicsSceneSnapshot &snapshot) {
  std::string out;
  appendTopologyValue(out, snapshot.shapes.size());
  for (const auto &shape : snapshot.shapes) {
    appendTopologyString(out, shape.shapeId);
    appendTopologyValue(out, shape.type);
    appendTopologyVector(out, shape.halfExtents);
    appendTopologyValue(out, shape.radius);
    appendTopologyValue(out, shape.height);
    appendTopologyValue(out, reinterpret_cast<uintptr_t>(shape.mesh.get()));
    appendTopologyValue(out, phPhysicsGroundKey(shape));
  }
  for (const auto &collider : snapshot.colliders) {
    appendTopologyString(out, collider.shapeId);
    appendTopologyVector(out, collider.localTransform.position());
    appendTopologyRotation(out, collider.localTransform.rotation());
  }
  return out;
}

// What the vertices of a deformable are and what holds them. With the same, one
// goes on in another model from where it is.
size_t placesOf(const PhPhysicsDeformableDesc &deformable) {
  std::string out;
  appendTopologyValue(out, deformable.dimension);
  appendTopologyValue(out, deformable.dof);
  appendTopologyValue(out, deformable.planar);
  appendTopologyValue(out, needsVertexBodies(deformable));
  appendTopologyVector(out, deformable.worldTransform.position());
  appendTopologyRotation(out, deformable.worldTransform.rotation());
  appendTopologyVector(out, deformable.worldTransform.scale());
  for (const auto *vertices :
       {&deformable.vertices, &deformable.restVertices}) {
    appendTopologyValue(out, vertices->size());
    for (const auto &vertex : *vertices)
      appendTopologyVector(out, vertex);
  }
  for (const auto *indices :
       {&deformable.elements, &deformable.fixedVertices, &deformable.softPins,
        &deformable.softControlPins}) {
    appendTopologyValue(out, indices->size());
    for (const uint32_t index : *indices)
      appendTopologyValue(out, index);
  }
  appendTopologyValue(out, deformable.cellCount.x());
  appendTopologyValue(out, deformable.cellCount.y());
  appendTopologyValue(out, deformable.cellCount.z());
  appendTopologyValue(out, deformable.pins.size());
  for (const auto &pin : deformable.pins) {
    appendTopologyValue(out, pin.vertex);
    appendTopologyString(out, pin.bodyId);
    appendTopologyVector(out, pin.localAnchor);
  }
  for (const auto &pin : deformable.controlPins) {
    appendTopologyValue(out, pin.controlPoint);
    appendTopologyString(out, pin.bodyId);
  }
  return std::hash<std::string>{}(out);
}

// What a rebuild depends on. Not what shapesOf() tells of.
std::string topologyOf(const PhPhysicsSceneSnapshot &snapshot) {
  std::string out;
  out.reserve(snapshot.shapes.size() * 64 + snapshot.colliders.size() * 128 +
              snapshot.bodies.size() * 128 + snapshot.joints.size() * 128);
  appendTopologyValue(out, snapshot.colliders.size());
  for (const auto &collider : snapshot.colliders) {
    appendTopologyString(out, collider.colliderId);
    appendTopologyString(out, collider.bodyId);
    appendTopologyString(out, collider.materialId);
    appendTopologyValue(out, collider.trigger);
    appendTopologyValue(out, collider.layer);
    appendTopologyValue(out, collider.mask);
    appendTopologyValue(out, collider.contactMargin);
    appendTopologyPlugin(out, collider.settings);
    appendTopologyVector(out, collider.surfaceLinearVelocity);
    appendTopologyVector(out, collider.surfaceAngularVelocity);
  }
  appendTopologyValue(out, snapshot.bodies.size());
  for (const auto &body : snapshot.bodies) {
    appendTopologyString(out, body.bodyId);
    appendTopologyString(out, body.nodeId);
    appendTopologyValue(out, body.motion);
    appendTopologyValue(out, body.mass);
    appendTopologyPlugin(out, body.settings);
    appendTopologyVector(out, body.centerOfMass);
    appendTopologyVector(out, body.inertiaDiagonal);
    appendTopologyRotation(out, body.inertiaRotation);
    appendTopologyValue(out, body.lockFlags);
    appendTopologyValue(out, body.continuousCollision);
    appendTopologyValue(out, body.sleepEnabled);
    appendTopologyValue(out, body.fluidModel);
    appendTopologyValue(out, body.buoyancyScale);
    appendTopologyValue(out, body.bluntDrag);
    appendTopologyValue(out, body.slenderDrag);
    appendTopologyValue(out, body.angularDrag);
    appendTopologyValue(out, body.kuttaLift);
    appendTopologyValue(out, body.magnusLift);
    appendTopologyVector(out, body.fluidSemiAxes);
    appendTopologyVector(out, body.fluidCenter);
    appendTopologyRotation(out, body.fluidRotation);
    appendTopologyValue(out, body.startAsleep);
    appendTopologyValue(out, body.collisionExclusions.size());
    for (const auto &excluded : body.collisionExclusions)
      appendTopologyString(out, excluded);
  }
  appendTopologyValue(out, snapshot.joints.size());
  for (const auto &joint : snapshot.joints) {
    appendTopologyString(out, joint.jointId);
    appendTopologyString(out, joint.bodyId);
    appendTopologyString(out, joint.connectedBodyId);
    appendTopologyValue(out, joint.type);
    appendTopologyVector(out, joint.anchor);
    appendTopologyVector(out, joint.axis);
    appendTopologyValue(out, joint.lowerLimit);
    appendTopologyValue(out, joint.upperLimit);
    appendTopologyString(out, limitSolver(joint.settings.get()));
    appendTopologyValue(out, joint.stiffness);
    appendTopologyValue(out, joint.damping);
    appendTopologyValue(out, joint.armature);
    appendTopologyValue(out, joint.frictionLoss);
    appendTopologyValue(out, joint.springReference);
    appendTopologyValue(out, joint.springYield);
    appendTopologyValue(out, joint.swingLimit);
    appendTopologyValue(out, joint.twistLimit);
    appendTopologyValue(out, joint.zero.has_value());
    if (joint.zero)
      appendTopologyRotation(out, *joint.zero);
    appendTopologyValue(out, joint.broken);
  }
  appendTopologyValue(out, snapshot.materials.size());
  for (const auto &material : snapshot.materials) {
    appendTopologyString(out, material.materialId);
    appendTopologyValue(out, material.contactDimensions);
    appendTopologyValue(out, material.friction);
    appendTopologyValue(out, material.rollingFriction);
    appendTopologyValue(out, material.torsionalFriction);
    appendTopologyValue(out, material.restitution);
    const auto *settings =
        dynamic_cast<const PhMujocoContactSettingsResource *>(
            material.settings.get());
    appendTopologyValue(out, settings != nullptr);
    if (settings) {
      appendTopologyValue(out, settings->timeConstant());
      appendTopologyValue(out, settings->dampingRatio());
      appendTopologyValue(out, settings->minImpedance());
      appendTopologyValue(out, settings->maxImpedance());
      appendTopologyValue(out, settings->impedanceWidth());
      appendTopologyValue(out, settings->impedanceMidpoint());
      appendTopologyValue(out, settings->impedancePower());
      appendTopologyValue(out, settings->contactDimensions());
      appendTopologyValue(out, settings->contactGap());
      appendTopologyValue(out, settings->priority());
      appendTopologyValue(out, settings->adhesion());
    }
  }
  appendTopologyValue(out, snapshot.tendons.size());
  for (const auto &tendon : snapshot.tendons) {
    appendTopologyString(out, tendon.tendonId);
    appendTopologyValue(out, tendon.minLength);
    appendTopologyValue(out, tendon.maxLength);
    appendTopologyValue(out, tendon.stiffness);
    appendTopologyValue(out, tendon.damping);
    appendTopologyValue(out, tendon.springMinLength);
    appendTopologyValue(out, tendon.springMaxLength);
    appendTopologyValue(out, tendon.springYield);
    appendTopologyValue(out, tendon.tensionReference);
    appendTopologyString(out, limitSolver(tendon.settings.get()));
    appendTopologyString(out, frictionSolver(tendon.frictionSettings.get()));
    appendTopologyValue(out, tendon.attachments.size());
    for (const auto &attachment : tendon.attachments) {
      appendTopologyValue(out, attachment.type);
      appendTopologyString(out, attachment.bodyId);
      appendTopologyVector(out, attachment.localAnchor);
      appendTopologyVector(out, attachment.localExitAnchor);
      appendTopologyString(out, attachment.colliderId);
      appendTopologyString(out, attachment.sideBodyId);
      appendTopologyVector(out, attachment.sideLocalAnchor);
      appendTopologyValue(out, attachment.wrappingActive);
      appendTopologyValue(out, attachment.turns);
      appendTopologyValue(out, attachment.capstanFriction);
      appendTopologyValue(out, attachment.pulleyDivisor);
    }
    appendTopologyValue(out, tendon.jointTerms.size());
    for (const auto &term : tendon.jointTerms) {
      appendTopologyString(out, term.jointId);
      appendTopologyValue(out, term.coefficient);
    }
  }
  appendTopologyValue(out, snapshot.actuators.size());
  for (const auto &actuator : snapshot.actuators) {
    appendTopologyString(out, actuator.actuatorId);
    appendTopologyValue(out, actuator.target);
    appendTopologyString(out, actuator.targetId);
    appendTopologyValue(out, actuator.type);
    appendTopologyValue(out, actuator.gear);
    // Set on the compiled model each step instead (applyControls).
    if (!setsGainsAtRuntime(actuator)) {
      appendTopologyValue(out, actuator.gain);
      appendTopologyValue(out, actuator.damping);
      appendTopologyValue(out, actuator.forceMin);
      appendTopologyValue(out, actuator.forceMax);
    }
    appendTopologyValue(out, actuator.bias);
    appendTopologyPlugin(out, actuator.settings);
    appendTopologyValue(out, actuator.ctrlMin);
    appendTopologyValue(out, actuator.ctrlMax);
    appendTopologyValue(out, actuator.muscle.lengthRangeMin);
    appendTopologyValue(out, actuator.muscle.lengthRangeMax);
    appendTopologyValue(out, actuator.muscle.operatingRangeMin);
    appendTopologyValue(out, actuator.muscle.operatingRangeMax);
    appendTopologyValue(out, actuator.muscle.peakForce);
    appendTopologyValue(out, actuator.muscle.normalizedLengthMin);
    appendTopologyValue(out, actuator.muscle.normalizedLengthMax);
    appendTopologyValue(out, actuator.muscle.normalizedVelocityMax);
    appendTopologyValue(out, actuator.muscle.passiveForceMax);
    appendTopologyValue(out, actuator.muscle.activeForceMax);
    appendTopologyValue(out, actuator.muscle.activationTimeConstant);
    appendTopologyValue(out, actuator.muscle.deactivationTimeConstant);
    appendTopologyValue(out, actuator.muscle.smoothingWidth);
    if (actuator.target == PhPhysicsActuatorTarget::DeformableTwist)
      appendTopologyValue(out, actuator.twistEdge);
    if (actuator.target == PhPhysicsActuatorTarget::Wrench) {
      // Its gears are not: they are written into the model in place
      // (applyControls), so a push that changes every frame does not
      // recompile the model every frame.
      appendTopologyVector(out, actuator.wrenchFrame.position());
      appendTopologyRotation(out, actuator.wrenchFrame.rotation());
    }
    if (actuator.target == PhPhysicsActuatorTarget::SliderCrank) {
      appendTopologyString(out, actuator.sliderCrank.crankBodyId);
      appendTopologyString(out, actuator.sliderCrank.sliderBodyId);
      appendTopologyVector(out, actuator.sliderCrank.crankLocalAnchor);
      appendTopologyVector(out, actuator.sliderCrank.sliderLocalAnchor);
      appendTopologyVector(out, actuator.sliderCrank.sliderLocalAxis);
      appendTopologyValue(out, actuator.sliderCrank.crankLength);
    }
  }
  appendTopologyValue(out, snapshot.jointCouplings.size());
  for (const auto &coupling : snapshot.jointCouplings) {
    appendTopologyString(out, coupling.couplingId);
    appendTopologyString(out, coupling.jointId1);
    appendTopologyString(out, coupling.jointId2);
    for (float coefficient : coupling.polycoef)
      appendTopologyValue(out, coefficient);
    appendTopologyString(out, constraintSolver(coupling.settings.get()));
  }
  appendTopologyValue(out, snapshot.deformables.size());
  for (const auto &deformable : snapshot.deformables) {
    appendTopologyString(out, deformable.deformableId);
    appendTopologyString(out, deformable.nodeId);
    appendTopologyValue(out, deformable.dimension);
    appendTopologyValue(out, deformable.dof);
    appendTopologyValue(out, deformable.mass);
    appendTopologyValue(out, deformable.radius);
    appendTopologyValue(out, deformable.layer);
    appendTopologyValue(out, deformable.mask);
    appendTopologyValue(out, deformable.contactDimensions);
    appendTopologyVector(out, deformable.friction);
    appendTopologyValue(out, deformable.contactMargin);
    appendTopologyValue(out, deformable.contactGap);
    appendTopologyValue(out, deformable.contactPriority);
    appendTopologyValue(out, deformable.intersectionFreeContact);
    appendTopologyValue(out, deformable.adhesion);
    appendTopologyValue(out, deformable.adhesionSide);
    appendTopologyValue(out, deformable.selfCollision);
    appendTopologyValue(out, deformable.equality);
    appendTopologyValue(out, deformable.edgeStiffness);
    appendTopologyValue(out, deformable.edgeDamping);
    appendTopologyValue(out, deformable.young);
    appendTopologyValue(out, deformable.poisson);
    appendTopologyValue(out, deformable.thickness);
    appendTopologyValue(out, deformable.elasticDamping);
    appendTopologyValue(out, deformable.elastic2d);
    appendTopologyValue(out, deformable.section);
    appendTopologyValue(out, deformable.sectionSize.x());
    appendTopologyValue(out, deformable.sectionSize.y());
    appendTopologyValue(out, deformable.shear);
    appendTopologyValue(out, deformable.yieldStrain.x());
    appendTopologyValue(out, deformable.yieldStrain.y());
    appendTopologyVector(out, deformable.worldTransform.position());
    appendTopologyRotation(out, deformable.worldTransform.rotation());
    appendTopologyVector(out, deformable.worldTransform.scale());
    for (float value : deformable.contactSolref)
      appendTopologyValue(out, value);
    for (float value : deformable.contactSolimp)
      appendTopologyValue(out, value);
    for (float value : deformable.edgeSolref)
      appendTopologyValue(out, value);
    for (float value : deformable.edgeSolimp)
      appendTopologyValue(out, value);
    appendTopologyValue(out, deformable.vertices.size());
    for (const auto &vertex : deformable.vertices)
      appendTopologyVector(out, vertex);
    appendTopologyValue(out, deformable.restVertices.size());
    for (const auto &vertex : deformable.restVertices)
      appendTopologyVector(out, vertex);
    appendTopologyValue(out, deformable.elements.size());
    for (uint32_t element : deformable.elements)
      appendTopologyValue(out, element);
    appendTopologyValue(out, deformable.fixedVertices.size());
    for (uint32_t vertex : deformable.fixedVertices)
      appendTopologyValue(out, vertex);
    appendTopologyValue(out, deformable.cellCount.x());
    appendTopologyValue(out, deformable.cellCount.y());
    appendTopologyValue(out, deformable.cellCount.z());
    appendTopologyValue(out, deformable.planar);
    appendTopologyValue(out, deformable.vertexDamping);
    appendTopologyValue(out, deformable.softPins.size());
    for (uint32_t vertex : deformable.softPins)
      appendTopologyValue(out, vertex);
    appendTopologyValue(out, deformable.pins.size());
    for (const auto &pin : deformable.pins) {
      appendTopologyValue(out, pin.vertex);
      appendTopologyString(out, pin.bodyId);
      appendTopologyVector(out, pin.localAnchor);
    }
    appendTopologyValue(out, deformable.controlPins.size());
    for (const auto &pin : deformable.controlPins) {
      appendTopologyValue(out, pin.controlPoint);
      appendTopologyString(out, pin.bodyId);
    }
    appendTopologyValue(out, deformable.softControlPins.size());
    for (uint32_t controlPoint : deformable.softControlPins)
      appendTopologyValue(out, controlPoint);
    for (float value : deformable.softPinSolref)
      appendTopologyValue(out, value);
    for (float value : deformable.softPinSolimp)
      appendTopologyValue(out, value);
  }
  appendTopologyValue(out, snapshot.tactileSensors.size());
  for (const auto &sensor : snapshot.tactileSensors) {
    appendTopologyString(out, sensor.sensorId);
    appendTopologyString(out, sensor.nodeId);
    appendTopologyString(out, sensor.bodyId);
    appendTopologyVector(out, sensor.localTransform.position());
    appendTopologyRotation(out, sensor.localTransform.rotation());
    appendTopologyValue(out, sensor.positions.size());
    for (const auto &position : sensor.positions)
      appendTopologyVector(out, position);
    for (const auto &normal : sensor.normals)
      appendTopologyVector(out, normal);
    for (const auto &tangent : sensor.tangent1)
      appendTopologyVector(out, tangent);
    for (const auto &tangent : sensor.tangent2)
      appendTopologyVector(out, tangent);
    appendTopologyValue(out, sensor.triangles.size());
    for (uint32_t index : sensor.triangles)
      appendTopologyValue(out, index);
  }
  const auto *settings = dynamic_cast<const PhMujocoSettingsResource *>(
      snapshot.world.settings.get());
  appendTopologyValue(out, settings != nullptr);
  if (settings) {
    appendTopologyValue(out, settings->integrator());
    appendTopologyValue(out, settings->solver());
    appendTopologyValue(out, settings->cone());
    appendTopologyValue(out, settings->frictionMix());
    appendTopologyValue(out, settings->solverMix());
    appendTopologyValue(out, settings->impedanceRatio());
    appendTopologyValue(out, settings->iterations());
    appendTopologyValue(out, settings->tolerance());
    appendTopologyValue(out, settings->timestep());
    appendTopologyValue(out, settings->noslipIterations());
    appendTopologyValue(out, settings->sdfIterations());
    appendTopologyValue(out, settings->disableFlags());
    appendTopologyValue(out, settings->enableFlags());
    appendTopologyValue(out, settings->memoryMegabytes());
    appendTopologyValue(out, settings->threadCount());
  }
  return out;
}

struct GeomRecord {
  std::string bodyId;
  std::string nodeId;
  std::string colliderId;
};

std::string xmlEscape(const std::string &value) {
  std::string out;
  out.reserve(value.size());
  for (char c : value) {
    switch (c) {
    case '&':
      out += "&amp;";
      break;
    case '<':
      out += "&lt;";
      break;
    case '>':
      out += "&gt;";
      break;
    case '"':
      out += "&quot;";
      break;
    case '\'':
      out += "&apos;";
      break;
    default:
      out += c;
      break;
    }
  }
  return out;
}

std::string safeName(const std::string &prefix, int index) {
  return prefix + "_" + std::to_string(index);
}

std::string vec3(const PhVector3f &v) {
  std::ostringstream out;
  out << std::setprecision(9) << v.x() << ' ' << v.y() << ' ' << v.z();
  return out.str();
}

std::string quat(const PhQuaternionf &q) {
  std::ostringstream out;
  out << std::setprecision(9) << q.w() << ' ' << q.x() << ' ' << q.y() << ' '
      << q.z();
  return out.str();
}

// Phantom is left handed and Y up; MuJoCo is right handed and Z up (its flex
// vertex equality is defined in the model's XY plane, so the generated model
// stays in MuJoCo's own frame). The two differ by swapping Y and Z -- a
// mirror, the same one PhMujocoImporter reads with, so a model imported and
// simulated is the file it came from.
//
// Points and directions swap. A rotation is conjugated by the mirror, which
// for a quaternion turns its axis the other way. An axial vector (angular
// velocity, torque, a hinge's axis) does too, so a hinge keeps its angle and
// a motor its sense. Triangles and tetrahedra swap two corners to keep
// facing out.
PhVector3f toMujoco(const PhVector3f &v) { return {v.x(), v.z(), v.y()}; }

PhVector3f toPhantom(const PhVector3f &v) { return {v.x(), v.z(), v.y()}; }

PhVector3f toMujocoAxial(const PhVector3f &v) { return -toMujoco(v); }

PhVector3f toPhantomAxial(const PhVector3f &v) { return -toPhantom(v); }

PhQuaternionf toMujoco(const PhQuaternionf &q) {
  return {q.w(), -q.x(), -q.z(), -q.y()};
}

PhQuaternionf toPhantom(const PhQuaternionf &q) { return toMujoco(q); }

// Corner order of a simplex across the mirror: a triangle or tetrahedron
// turns over, so its second and third corners trade places.
template <typename Index>
std::vector<Index> rewound(const std::vector<Index> &indices, size_t size) {
  std::vector<Index> out = indices;
  if (size >= 3)
    for (size_t i = 0; i + size <= out.size(); i += size)
      std::swap(out[i + 1], out[i + 2]);
  return out;
}

PhVector3f toMujocoExtents(const PhVector3f &v) {
  return {v.x(), v.z(), v.y()};
}

const char *selfCollisionName(PhPhysicsDeformableSelfCollision mode) {
  switch (mode) {
  case PhPhysicsDeformableSelfCollision::None:
    return "none";
  case PhPhysicsDeformableSelfCollision::Narrow:
    return "narrow";
  case PhPhysicsDeformableSelfCollision::Bvh:
    return "bvh";
  case PhPhysicsDeformableSelfCollision::Sap:
    return "sap";
  default:
    return "auto";
  }
}

const char *adhesionSideName(PhPhysicsDeformableSide side) {
  switch (side) {
  case PhPhysicsDeformableSide::Front:
    return "pos";
  case PhPhysicsDeformableSide::Back:
    return "neg";
  default:
    return "both";
  }
}

const char *elastic2dName(PhPhysicsDeformableElastic2d mode) {
  switch (mode) {
  case PhPhysicsDeformableElastic2d::Bend:
    return "bend";
  case PhPhysicsDeformableElastic2d::Stretch:
    return "stretch";
  case PhPhysicsDeformableElastic2d::Both:
    return "both";
  default:
    return "none";
  }
}

const char *deformableDofName(const PhPhysicsDeformableDesc &deformable) {
  switch (deformable.dof) {
  case PhPhysicsDeformableDof::Radial:
    return "radial";
  case PhPhysicsDeformableDof::Trilinear:
    return "trilinear";
  case PhPhysicsDeformableDof::Quadratic:
    return "quadratic";
  default:
    return deformable.planar ? "2d" : "full";
  }
}

const char *deformableEqualityName(PhPhysicsDeformableEquality equality) {
  switch (equality) {
  case PhPhysicsDeformableEquality::Edge:
  // MuJoCo 4 dropped the vertex equality; edge equality is what it names in its
  // place for a cloth.
  case PhPhysicsDeformableEquality::Vertex:
    return "true";
  case PhPhysicsDeformableEquality::Strain:
    return "strain";
  default:
    return "false";
  }
}

// The body MuJoCo generates for one interpolation node. Nodes are laid out as
// a grid over the cells, x outermost, in MuJoCo's axes.
std::string controlBodyName(const std::string &deformableName,
                            const PhPhysicsDeformableDesc &deformable,
                            uint32_t controlPoint) {
  int order = 0;
  if (deformable.dof == PhPhysicsDeformableDof::Trilinear)
    order = 1;
  else if (deformable.dof == PhPhysicsDeformableDof::Quadratic)
    order = 2;
  else
    return {};
  const auto nodes = [&](int cells) {
    return static_cast<uint32_t>(std::max(cells, 1) * order + 1);
  };
  const uint32_t nodesY = nodes(deformable.cellCount.z());
  const uint32_t nodesZ = nodes(deformable.cellCount.y());
  if (controlPoint >= nodes(deformable.cellCount.x()) * nodesY * nodesZ)
    return {};
  const uint32_t x = controlPoint / (nodesY * nodesZ);
  const uint32_t y = (controlPoint / nodesZ) % nodesY;
  const uint32_t z = controlPoint % nodesZ;
  return deformableName + '_' + std::to_string(x) + '_' + std::to_string(y) +
         '_' + std::to_string(z);
}

// MuJoCo rejects a size of zero. Anything a scene actually states is kept,
// however thin: a playing card is a third of a millimetre.
constexpr float minimumShapeSize = 1.0e-6f;

std::string sizeForShape(const PhCollisionShapeDesc &shape) {
  std::ostringstream out;
  out << std::setprecision(9);
  switch (shape.type) {
  case PhCollisionShapeType::Box:
    out << std::max(shape.halfExtents.x(), minimumShapeSize) << ' '
        << std::max(shape.halfExtents.z(), minimumShapeSize) << ' '
        << std::max(shape.halfExtents.y(), minimumShapeSize);
    break;
  case PhCollisionShapeType::Sphere:
    out << std::max(shape.radius, minimumShapeSize);
    break;
  case PhCollisionShapeType::Capsule:
    out << std::max(shape.radius, minimumShapeSize) << ' '
        << std::max(shape.height * 0.5f - shape.radius, minimumShapeSize);
    break;
  case PhCollisionShapeType::Cylinder:
    out << std::max(shape.radius, minimumShapeSize) << ' '
        << std::max(shape.height * 0.5f, minimumShapeSize);
    break;
  case PhCollisionShapeType::Ellipsoid:
    out << std::max(shape.halfExtents.x(), minimumShapeSize) << ' '
        << std::max(shape.halfExtents.z(), minimumShapeSize) << ' '
        << std::max(shape.halfExtents.y(), minimumShapeSize);
    break;
  case PhCollisionShapeType::Plane:
    // MuJoCo plane size = X/Y render half-extents + grid spacing. Phantom
    // states the plane about +Y, so its extents lie in X/Z.
    out << std::max(shape.halfExtents.x(), 0.0f) << ' '
        << std::max(shape.halfExtents.z(), 0.0f) << ' '
        << std::max(shape.halfExtents.y(), 0.05f);
    break;
  case PhCollisionShapeType::ConvexHull:
  case PhCollisionShapeType::TriangleMesh:
  case PhCollisionShapeType::HeightField:
    out << "0.5 0.5 0.5";
    break;
  }
  return out.str();
}

// Approximate solid volume, used to split a body's mass across its geoms so the
// distribution (hence total mass, buoyancy and inertia) matches a uniform-
// density source model instead of piling all mass on one geom.
float shapeVolume(const PhCollisionShapeDesc &shape) {
  constexpr float kPi = 3.14159265f;
  const float r = std::max(shape.radius, 0.0f);
  switch (shape.type) {
  case PhCollisionShapeType::Box:
    return 8.0f * std::max(shape.halfExtents.x(), 0.0f) *
           std::max(shape.halfExtents.y(), 0.0f) *
           std::max(shape.halfExtents.z(), 0.0f);
  case PhCollisionShapeType::Sphere:
    return 4.0f / 3.0f * kPi * r * r * r;
  case PhCollisionShapeType::Capsule: {
    const float cyl = std::max(shape.height - 2.0f * r, 0.0f);
    return kPi * r * r * cyl + 4.0f / 3.0f * kPi * r * r * r;
  }
  case PhCollisionShapeType::Cylinder:
    return kPi * r * r * std::max(shape.height, 0.0f);
  case PhCollisionShapeType::Ellipsoid:
    return 4.0f / 3.0f * kPi * std::max(shape.halfExtents.x(), 0.0f) *
           std::max(shape.halfExtents.y(), 0.0f) *
           std::max(shape.halfExtents.z(), 0.0f);
  case PhCollisionShapeType::Plane:
  case PhCollisionShapeType::ConvexHull:
  case PhCollisionShapeType::TriangleMesh:
  case PhCollisionShapeType::HeightField:
    return 0.0f;
  }
  return 0.0f;
}

// Shapes whose geometry comes from a mesh rather than from parameters.
bool usesMeshGeometry(PhCollisionShapeType type) {
  return type == PhCollisionShapeType::ConvexHull ||
         type == PhCollisionShapeType::TriangleMesh;
}

const char *geomTypeForShape(PhCollisionShapeType type) {
  switch (type) {
  case PhCollisionShapeType::Box:
    return "box";
  case PhCollisionShapeType::Sphere:
    return "sphere";
  case PhCollisionShapeType::Capsule:
    return "capsule";
  case PhCollisionShapeType::Cylinder:
    return "cylinder";
  case PhCollisionShapeType::Ellipsoid:
    return "ellipsoid";
  case PhCollisionShapeType::Plane:
    return "plane";
  case PhCollisionShapeType::ConvexHull:
  case PhCollisionShapeType::TriangleMesh:
    return "mesh";
  case PhCollisionShapeType::HeightField:
    return "hfield";
  }
  return "box";
}

PhVector3f toMujocoVector3(const mjtNum *v) {
  return {static_cast<float>(v[0]), static_cast<float>(v[1]),
          static_cast<float>(v[2])};
}

PhQuaternionf toMujocoQuaternion(const mjtNum *q) {
  return {static_cast<float>(q[0]), static_cast<float>(q[1]),
          static_cast<float>(q[2]), static_cast<float>(q[3])};
}

void setFreeJointVelocity(const mjModel *model, mjData *data, int qposAdr,
                          int qvelAdr, int bodyIndex,
                          const PhVector3f &linearVelocity,
                          const PhVector3f &angularVelocity) {
  if (!model || !data || qposAdr < 0 || qvelAdr < 0 || bodyIndex < 0)
    return;
  const PhQuaternionf rotation = toMujocoQuaternion(data->qpos + qposAdr + 3);
  const PhVector3f nativeLinearVelocity = toMujoco(linearVelocity);
  const PhVector3f nativeAngularVelocity = toMujocoAxial(angularVelocity);
  const PhVector3f localCenter =
      toMujocoVector3(&model->body_ipos[3 * bodyIndex]);
  const PhVector3f centerOffset = rotation * localCenter;
  const PhVector3f originVelocity =
      nativeLinearVelocity - nativeAngularVelocity.cross(centerOffset);
  const PhVector3f localAngularVelocity =
      rotation.inverse() * nativeAngularVelocity;
  for (int axis = 0; axis < 3; ++axis) {
    data->qvel[qvelAdr + axis] = originVelocity[axis];
    data->qvel[qvelAdr + 3 + axis] = localAngularVelocity[axis];
  }
}

void setFreeJointState(const mjModel *model, mjData *data, int qposAdr,
                       int qvelAdr, int bodyIndex,
                       const PhTransformf &transform,
                       const PhVector3f &linearVelocity,
                       const PhVector3f &angularVelocity) {
  if (!model || !data || qposAdr < 0 || qvelAdr < 0 || bodyIndex < 0)
    return;

  const PhVector3f position = toMujoco(transform.position());
  const PhQuaternionf rotation = toMujoco(transform.rotation());
  data->qpos[qposAdr + 0] = position.x();
  data->qpos[qposAdr + 1] = position.y();
  data->qpos[qposAdr + 2] = position.z();
  data->qpos[qposAdr + 3] = rotation.w();
  data->qpos[qposAdr + 4] = rotation.x();
  data->qpos[qposAdr + 5] = rotation.y();
  data->qpos[qposAdr + 6] = rotation.z();
  setFreeJointVelocity(model, data, qposAdr, qvelAdr, bodyIndex, linearVelocity,
                       angularVelocity);
  mj_normalizeQuat(model, data->qpos);
}

// What a joint has come to, on to the same one of another model.
bool copyJoint(const mjModel *from, const mjData *was, int joint,
               const mjModel *to, mjData *is, int other) {
  if (joint < 0 || other < 0 || from->jnt_type[joint] != to->jnt_type[other])
    return false;
  const int type = to->jnt_type[other];
  const int places = type == mjJNT_FREE ? 7 : type == mjJNT_BALL ? 4 : 1;
  const int freedoms = type == mjJNT_FREE ? 6 : type == mjJNT_BALL ? 3 : 1;
  mju_copy(is->qpos + to->jnt_qposadr[other],
           was->qpos + from->jnt_qposadr[joint], places);
  const int dof = from->jnt_dofadr[joint], next = to->jnt_dofadr[other];
  mju_copy(is->qvel + next, was->qvel + dof, freedoms);
  mju_copy(is->qacc_warmstart + next, was->qacc_warmstart + dof, freedoms);
  if (from->jnt_plasticadr[joint] >= 0 && to->jnt_plasticadr[other] >= 0)
    mju_copy(is->plastic + to->jnt_plasticadr[other],
             was->plastic + from->jnt_plasticadr[joint], places);
  return true;
}

// `pose` as seen from `frame`, and one seen from it in the world: of bodies,
// which have no scale.
PhTransformf within(const PhTransformf &frame, const PhTransformf &pose) {
  PhTransformf local = pose;
  const PhQuaternionf back = frame.rotation().inverse();
  local.setPosition(back * PhVector3f(pose.position() - frame.position()));
  local.setRotation((back * pose.rotation()).normalized());
  return local;
}

PhTransformf outOf(const PhTransformf &frame, const PhTransformf &local) {
  PhTransformf pose = local;
  pose.setPosition(
      PhVector3f(frame.position() + frame.rotation() * local.position()));
  pose.setRotation((frame.rotation() * local.rotation()).normalized());
  return pose;
}

// Whether two shapes are the same to collide with.
bool isSameShape(const PhCollisionShapeDesc &a, const PhCollisionShapeDesc &b) {
  return a.type == b.type && a.halfExtents == b.halfExtents &&
         a.radius == b.radius && a.height == b.height && a.mesh == b.mesh &&
         phPhysicsGroundKey(a) == phPhysicsGroundKey(b);
}

void setMocapState(const mjModel *model, mjData *data, int mocapId,
                   const PhTransformf &transform) {
  if (!model || !data || mocapId < 0)
    return;

  const PhVector3f position = toMujoco(transform.position());
  const PhQuaternionf rotation = toMujoco(transform.rotation());
  data->mocap_pos[3 * mocapId + 0] = position.x();
  data->mocap_pos[3 * mocapId + 1] = position.y();
  data->mocap_pos[3 * mocapId + 2] = position.z();
  data->mocap_quat[4 * mocapId + 0] = rotation.w();
  data->mocap_quat[4 * mocapId + 1] = rotation.x();
  data->mocap_quat[4 * mocapId + 2] = rotation.y();
  data->mocap_quat[4 * mocapId + 3] = rotation.z();
}
} // namespace

struct PhMujocoWorld::Impl {
  struct BodyRecord {
    std::string bodyId;
    std::string nodeId;
    std::string bodyName;
    PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Static;
    int bodyIndex = -1;
    int qposAdr = -1;
    int qvelAdr = -1;
    int mocapId = -1;
    // What the scene was told last. Another pose there has been given to it.
    PhTransformf saidPose;
    PhVector3f saidVelocity = PhVector3f::Zero();
    PhVector3f saidTurning = PhVector3f::Zero();
    bool isSaid = false;
  };

  struct DeformableRecord {
    std::string deformableId;
    std::string nodeId;
    int flexIndex = -1;
    // The bodies its vertices move with, that are its own, and which of them do
    // so with each.
    struct Part {
      int bodyIndex;
      std::vector<uint32_t> vertices;
    };
    std::vector<Part> parts;
  };

  struct TactileSensorRecord {
    std::string sensorId;
    std::string nodeId;
    int sensorIndex = -1;
  };

  explicit Impl(const PhPhysicsWorldDesc &worldDesc) : desc(worldDesc) {}

  ~Impl() { clearModel(); }

  // A model that another takes over from, and what has become of it.
  struct Before {
    std::unique_ptr<mjModel, void (*)(mjModel *)> model{nullptr,
                                                        mj_deleteModel};
    std::unique_ptr<mjData, void (*)(mjData *)> data{nullptr, mj_deleteData};
    std::unordered_map<std::string, BodyRecord> bodies;
    std::unordered_map<std::string, std::string> joints;
    std::unordered_map<std::string, std::string> tendons;
    std::unordered_map<std::string, std::string> actuators;
    std::unordered_map<std::string, std::string> equalities;
    std::unordered_map<std::string, std::string> deformables;
    std::unordered_map<std::string, size_t> places;
    std::unordered_map<const PhMujocoPluginSettingsResource *, std::string>
        plugins;

    explicit operator bool() const { return data != nullptr; }
    static int find(const mjModel *in, mjtObj type,
                    const std::unordered_map<std::string, std::string> &names,
                    const std::string &id) {
      const auto name = names.find(id);
      return name == names.end() ? -1
                                 : mj_name2id(in, type, name->second.c_str());
    }
    int find(mjtObj type,
             const std::unordered_map<std::string, std::string> &names,
             const std::string &id) const {
      return data ? find(model.get(), type, names, id) : -1;
    }
    bool isAsleep(const std::string &bodyId) const {
      const auto body = bodies.find(bodyId);
      if (body == bodies.end())
        return false;
      const int tree = model->body_treeid[body->second.bodyIndex];
      return tree >= 0 && data->tree_asleep[tree] >= 0;
    }
  };

  // Leaves no model. One MuJoCo refused left nothing to take over: what there
  // was before it still holds.
  void keepModel() {
    if (!model || !data)
      return;
    before.model.reset(std::exchange(model, nullptr));
    before.data.reset(std::exchange(data, nullptr));
    before.bodies = std::move(bodiesById);
    before.joints = std::move(jointNamesById);
    before.tendons = std::move(tendonNamesById);
    before.actuators = std::move(actuatorNamesById);
    before.equalities = std::move(equalityNamesById);
    before.deformables = std::move(deformableNamesById);
    before.places = std::move(placesById);
    before.plugins = std::move(pluginNames);
  }

  void clearModel() {
    scratch.reset();
    if (data) {
      mj_deleteData(data);
      data = nullptr;
    }
    if (model) {
      mj_deleteModel(model);
      model = nullptr;
    }
    bodiesById.clear();
    deformablesById.clear();
    tactileSensorsById.clear();
    tactileSensorsById.clear();
    geomRecordsById.clear();
    contactEvents.clear();
    authoredDofDamping.clear();
  }

  void buildMaps(const PhPhysicsSceneSnapshot &snapshot) {
    desc = snapshot.world;
    denseEqualityVolume =
        std::ranges::any_of(snapshot.deformables, [](const auto &deformable) {
          return deformable.dimension == 3 &&
                 deformable.vertices.size() >= 256 &&
                 deformable.equality != PhPhysicsDeformableEquality::None;
        });
    shapesById.clear();
    materialsById.clear();
    collidersByBodyId.clear();
    tactileSensorsByBodyId.clear();
    for (const auto &shape : snapshot.shapes)
      shapesById[shape.shapeId] = shape;
    for (const auto &material : snapshot.materials)
      materialsById[material.materialId] = material;
    for (const auto &collider : snapshot.colliders)
      collidersByBodyId[collider.bodyId].push_back(collider);
    for (const auto &sensor : snapshot.tactileSensors)
      tactileSensorsByBodyId[sensor.bodyId].push_back(sensor);
  }

  const char *jointTypeName(PhPhysicsJointType t) const {
    switch (t) {
    case PhPhysicsJointType::Slider:
      return "slide";
    case PhPhysicsJointType::Ball:
      return "ball";
    default: // Hinge / Generic6Dof -> hinge best effort
      return "hinge";
    }
  }

  // A fixed joint is the absence of a degree of freedom: MuJoCo welds a body to
  // its parent by giving it no joint at all. Emitting a hinge instead -- which
  // is what a catch-all mapping does -- lets a welded body swing freely.
  static bool isWeld(PhPhysicsJointType t) {
    return t == PhPhysicsJointType::Fixed;
  }

  float displacedVolume(const std::string &bodyId) const {
    auto colliderIt = collidersByBodyId.find(bodyId);
    if (colliderIt == collidersByBodyId.end())
      return 0.0f;
    float volume = 0.0f;
    for (const auto &collider : colliderIt->second) {
      auto shapeIt = shapesById.find(collider.shapeId);
      if (shapeIt != shapesById.end())
        volume += shapeVolume(shapeIt->second);
    }
    return volume;
  }

  // What of its weight a body does not feel: gravity that is not for it, and
  // what it displaces.
  float upliftOf(const PhPhysicsBodyDesc &body) const {
    float uplift = 1.0f - body.gravityScale;
    if (body.motion == PhPhysicsBodyMotion::Dynamic &&
        body.fluidModel != PhPhysicsFluidModel::Disabled &&
        body.buoyancyScale > 0.0f && body.mass > 0.0f) {
      const float density =
          desc.fluidDensity > 0.0f ? desc.fluidDensity : body.fluidDensity;
      if (density > 0.0f)
        uplift += density * displacedVolume(body.bodyId) / body.mass *
                  body.buoyancyScale;
    }
    return uplift;
  }

  // Not one that has been woken since.
  bool startsAsleep(const PhPhysicsBodyDesc &body) const {
    return body.startAsleep && (!before.bodies.contains(body.bodyId) ||
                                before.isAsleep(body.bodyId));
  }

  // Emit the mass distribution a body states itself; returns whether it does.
  static bool emitInertia(std::ostringstream &xml,
                          const PhPhysicsBodyDesc &body,
                          const std::string &indent) {
    if (!(body.inertiaDiagonal.x() > 0.0f || body.inertiaDiagonal.y() > 0.0f ||
          body.inertiaDiagonal.z() > 0.0f))
      return false;
    xml << indent << "  <inertial pos=\"" << vec3(toMujoco(body.centerOfMass))
        << "\" quat=\"" << quat(toMujoco(body.inertiaRotation)) << "\" mass=\""
        << std::setprecision(9) << std::max(body.mass, 0.000001f)
        << "\" diaginertia=\"" << vec3(toMujocoExtents(body.inertiaDiagonal))
        << "\"/>\n";
    return true;
  }

  // Emit one body's geoms; returns whether any geom was written.
  bool emitGeoms(std::ostringstream &xml, const PhPhysicsBodyDesc &body,
                 const std::string &indent, int &geomIndex) {
    auto colliderIt = collidersByBodyId.find(body.bodyId);
    if (colliderIt == collidersByBodyId.end())
      return false;

    // Split the body mass across geoms by volume so total mass, buoyancy and
    // inertia match a uniform-density source (rather than piling it on one
    // geom, which would misplace inertia and skew a near-neutral buoyancy
    // balance). Massless remainder geoms are avoided because MuJoCo would
    // otherwise assign them the default density (1000) and wildly inflate the
    // body.
    std::vector<const PhPhysicsColliderDesc *> geomColliders;
    std::vector<const PhCollisionShapeDesc *> geomShapes;
    float totalVolume = 0.0f;
    for (const auto &collider : colliderIt->second) {
      auto shapeIt = shapesById.find(collider.shapeId);
      if (shapeIt == shapesById.end())
        continue;
      // The ground of no picture yet, or one that would itself fall.
      if (shapeIt->second.type == PhCollisionShapeType::HeightField &&
          !pluginOf(collider.settings) &&
          (!groundNamesByShapeId.contains(collider.shapeId) ||
           body.motion == PhPhysicsBodyMotion::Dynamic))
        continue;
      geomColliders.push_back(&collider);
      geomShapes.push_back(&shapeIt->second);
      totalVolume += shapeVolume(shapeIt->second);
    }
    if (geomColliders.empty())
      return false;

    for (size_t i = 0; i < geomColliders.size(); ++i) {
      const auto &collider = *geomColliders[i];
      const auto &shape = *geomShapes[i];
      const auto geomName = safeName("geom", geomIndex++);
      geomRecordsByName[geomName] = {body.bodyId, body.nodeId,
                                     collider.colliderId};
      geomNamesByColliderId[collider.colliderId] = geomName;
      // MuJoCo states friction as sliding / torsional / rolling.
      PhPhysicsMaterialDesc contact;
      auto materialIt = materialsById.find(collider.materialId);
      if (materialIt != materialsById.end())
        contact = materialIt->second;
      // A mesh geom takes its extent from the asset, so it carries a mesh
      // reference where the others carry a size.
      const auto meshNameIt = meshNamesByShapeId.find(shape.shapeId);
      const bool asMesh = meshNameIt != meshNamesByShapeId.end();
      // A plugin's signed distance field is the shape; the mesh it generates
      // only bounds and shows it.
      const auto *plugin = pluginOf(collider.settings);
      // A triangle mesh collides as the surface it is, which MuJoCo does
      // through the mesh's distance field; a hull would fill its hollows.
      // MuJoCo's tactile sensor cannot sample such a field, so a world with
      // one keeps the hull.
      const bool asField =
          plugin ||
          (asMesh && shape.type == PhCollisionShapeType::TriangleMesh &&
           tactileSensorsByBodyId.empty());
      xml << indent << "  <geom name=\"" << xmlEscape(geomName) << "\" type=\""
          << (asField  ? "sdf"
              : asMesh ? "mesh"
                       : geomTypeForShape(shape.type))
          << "\" ";
      if (plugin)
        xml << "mesh=\"" << sdfMeshNamesByPlugin[plugin] << "\"";
      else if (asMesh)
        xml << "mesh=\"" << xmlEscape(meshNameIt->second) << "\"";
      else if (shape.type == PhCollisionShapeType::HeightField)
        xml << "hfield=\"" << groundNamesByShapeId.at(shape.shapeId) << "\"";
      else
        xml << "size=\"" << sizeForShape(shape) << "\"";
      PhVector3f origin = collider.localTransform.position();
      // MuJoCo's begins at its lowest point.
      if (!plugin && shape.type == PhCollisionShapeType::HeightField)
        origin += collider.localTransform.rotation() *
                  PhVector3f(0.0f, shape.heights->range.x(), 0.0f);
      xml << " pos=\"" << vec3(toMujoco(origin)) << "\" quat=\""
          << quat(toMujoco(collider.localTransform.rotation()))
          << "\" friction=\"" << std::setprecision(9) << contact.friction << ' '
          << contact.torsionalFriction << ' ' << contact.rollingFriction
          << "\"";
      // Contact softness, when the material carries our own settings. Another
      // backend leaves MuJoCo's defaults in place, while the portable contact
      // dimension still controls whether sliding friction is active.
      if (const auto *cs =
              dynamic_cast<const PhMujocoContactSettingsResource *>(
                  contact.settings.get())) {
        xml << " solref=\"" << cs->timeConstant() << ' ' << cs->dampingRatio()
            << "\" solimp=\"" << cs->minImpedance() << ' ' << cs->maxImpedance()
            << ' ' << cs->impedanceWidth() << ' ' << cs->impedanceMidpoint()
            << ' ' << cs->impedancePower() << "\" condim=\""
            << cs->contactDimensions() << "\" gap=\"" << cs->contactGap()
            << "\" priority=\"" << cs->priority() << "\"";
        if (cs->adhesion() > 0.0f)
          xml << " adhesion=\"" << cs->adhesion() << "\"";
      } else
        xml << " condim=\"" << contact.contactDimensions << "\"";
      if (collider.contactMargin > 0.0f)
        xml << " margin=\"" << std::setprecision(9) << collider.contactMargin
            << "\"";
      if (collider.surfaceLinearVelocity.squaredNorm() > 0.0f ||
          collider.surfaceAngularVelocity.squaredNorm() > 0.0f) {
        xml << " surfacevel=\""
            << vec3(toMujoco(collider.surfaceLinearVelocity)) << ' '
            << vec3(toMujocoAxial(collider.surfaceAngularVelocity)) << "\"";
      }
      // The colliders are what the medium acts on unless the body names an
      // ellipsoid of its own.
      if (!hasFluidEllipsoid(body))
        xml << fluidShape(body);
      if (collider.trigger)
        xml << " contype=\"0\" conaffinity=\"0\"";
      else
        xml << " contype=\"" << (collider.layer & 0x7fffu)
            << "\" conaffinity=\"" << (collider.mask & 0x7fffu) << "\"";
      if (body.motion == PhPhysicsBodyMotion::Dynamic) {
        const float total = std::max(body.mass, 1.0e-9f);
        const float frac =
            totalVolume > 0.0f
                ? shapeVolume(shape) / totalVolume
                : 1.0f / static_cast<float>(geomColliders.size());
        xml << " mass=\"" << std::setprecision(9) << total * frac << "\"";
      }
      if (plugin) {
        xml << ">\n"
            << indent << "    <plugin instance=\"" << pluginNames[plugin]
            << "\"/>\n"
            << indent << "  </geom>\n";
        sdfGeoms.emplace_back(geomName, collider.localTransform);
      } else {
        xml << "/>\n";
      }
    }
    return true;
  }

  std::string buildXml(const PhPhysicsSceneSnapshot &snapshot) {
    // Index bodies and the joint-defined parent/child relationships so we can
    // rebuild MuJoCo's nested body tree (required for articulation).
    std::unordered_map<std::string, const PhPhysicsBodyDesc *> bodyById;
    for (const auto &b : snapshot.bodies)
      bodyById[b.bodyId] = &b;

    std::unordered_map<std::string, std::vector<const PhPhysicsJointDesc *>>
        jointsByChild;
    std::unordered_map<std::string, std::vector<std::string>> childrenByParent;
    std::unordered_map<std::string, std::string> parentOf;
    // A body can carry more than one joint (e.g. three slide joints stacked
    // into a translation-only particle), and every one of them names the same
    // connectedBodyId. childrenByParent must list that child once regardless,
    // or emitBody below walks it once per joint and mints that many exactly
    // coincident duplicate bodies -- which then explode apart on contact.
    std::unordered_set<std::string> childListed;
    // A body hangs off one other: the one its first joint names. A joint to
    // anything else closes a loop, which MuJoCo states as an equality.
    std::vector<const PhPhysicsJointDesc *> loopJoints;
    for (const auto &j : snapshot.joints) {
      if (!bodyById.count(j.bodyId))
        continue;
      // A body posed from outside has no joint to obey, and MuJoCo holds it (a
      // mocap body) only directly under the world: a robot being followed
      // comes apart here into its links, each where its node puts it. What
      // named these joints -- servos, couplings -- is left out with them.
      if (bodyById[j.bodyId]->motion == PhPhysicsBodyMotion::Kinematic)
        continue;
      auto &treeJoints = jointsByChild[j.bodyId];
      if (!treeJoints.empty() &&
          treeJoints.front()->connectedBodyId != j.connectedBodyId) {
        loopJoints.push_back(&j);
        continue;
      }
      treeJoints.push_back(&j);
      if (bodyById.count(j.connectedBodyId)) {
        parentOf[j.bodyId] = j.connectedBodyId;
        if (childListed.insert(j.bodyId).second)
          childrenByParent[j.connectedBodyId].push_back(j.bodyId);
      }
    }

    // Spatial tendons need a named <site> on each endpoint body; collect the
    // sites to emit inside their bodies and the tendon endpoints to emit after.
    struct SiteEntry {
      std::string name;
      PhVector3f position{0.0f, 0.0f, 0.0f};
      PhVector3f zAxis{0.0f, 1.0f, 0.0f};
      bool oriented = false;
      PhQuaternionf rotation{1.0f, 0.0f, 0.0f, 0.0f};
      bool framed = false;
    };
    std::unordered_map<std::string, std::vector<SiteEntry>> sitesByBody;
    struct TendonPathEntry {
      const PhPhysicsTendonAttachment *attachment = nullptr;
      std::string site;
      std::string sideSite;
    };
    struct TendonEntry {
      std::vector<TendonPathEntry> path;
      const PhPhysicsTendonDesc *desc;
    };
    std::vector<TendonEntry> tendonEntries;
    std::vector<const PhPhysicsTendonDesc *> fixedTendons;
    int tendonIndexCounter = 0;
    int siteIndex = 0;
    // Reuse one site per (body, anchor) so tendons sharing an attachment point
    // (e.g. several balloons on one weight) reference the same site, matching a
    // hand-written model instead of stacking coincident duplicates.
    std::map<std::pair<std::string, std::array<int, 3>>, std::string>
        siteByAnchor;
    auto siteFor = [&](const std::string &bodyId, const PhVector3f &anchor) {
      const std::array<int, 3> key{
          static_cast<int>(std::lround(anchor.x() * 1e5f)),
          static_cast<int>(std::lround(anchor.y() * 1e5f)),
          static_cast<int>(std::lround(anchor.z() * 1e5f))};
      auto it = siteByAnchor.find({bodyId, key});
      if (it != siteByAnchor.end())
        return it->second;
      const auto name = safeName("tsite", siteIndex++);
      siteByAnchor.emplace(std::make_pair(bodyId, key), name);
      sitesByBody[bodyId].push_back({name, anchor});
      return name;
    };
    for (const auto &tn : snapshot.tendons) {
      if (!tn.jointTerms.empty()) {
        fixedTendons.push_back(&tn); // emitted after the joints are named
        continue;
      }
      // Every waypoint must resolve; a gap would silently shorten the path.
      bool routable = tn.attachments.size() >= 2;
      for (const auto &attachment : tn.attachments)
        routable = routable && bodyById.count(attachment.bodyId) > 0;
      if (!routable)
        continue;
      std::vector<TendonPathEntry> path;
      path.reserve(tn.attachments.size());
      for (const auto &attachment : tn.attachments) {
        TendonPathEntry entry;
        entry.attachment = &attachment;
        if (attachment.type == PhPhysicsTendonAttachmentType::Point)
          entry.site = siteFor(attachment.bodyId, attachment.localAnchor);
        else if (!attachment.sideBodyId.empty())
          entry.sideSite =
              siteFor(attachment.sideBodyId, attachment.sideLocalAnchor);
        path.push_back(std::move(entry));
      }
      tendonEntries.push_back({std::move(path), &tn});
    }

    struct SliderCrankSites {
      std::string crank;
      std::string slider;
    };
    std::unordered_map<std::string, std::string> wrenchSitesByActuatorId;
    for (const auto &actuator : snapshot.actuators) {
      if (actuator.target != PhPhysicsActuatorTarget::Wrench ||
          !bodyById.count(actuator.targetId))
        continue;
      const std::string site = safeName("wrenchsite", siteIndex++);
      SiteEntry entry{site, actuator.wrenchFrame.position()};
      entry.rotation = actuator.wrenchFrame.rotation();
      entry.framed = true;
      sitesByBody[actuator.targetId].push_back(std::move(entry));
      wrenchSitesByActuatorId.emplace(actuator.actuatorId, site);
    }
    std::unordered_map<std::string, SliderCrankSites>
        sliderCrankSitesByActuatorId;
    for (const auto &actuator : snapshot.actuators) {
      if (actuator.target != PhPhysicsActuatorTarget::SliderCrank)
        continue;
      const auto &transmission = actuator.sliderCrank;
      if (!bodyById.count(transmission.crankBodyId) ||
          !bodyById.count(transmission.sliderBodyId) ||
          transmission.crankLength <= 0.0f)
        continue;
      SliderCrankSites sites{safeName("cranksite", siteIndex++),
                             safeName("slidersite", siteIndex++)};
      sitesByBody[transmission.crankBodyId].push_back(
          {sites.crank, transmission.crankLocalAnchor});
      sitesByBody[transmission.sliderBodyId].push_back(
          {sites.slider, transmission.sliderLocalAnchor,
           transmission.sliderLocalAxis, true});
      sliderCrankSitesByActuatorId.emplace(actuator.actuatorId,
                                           std::move(sites));
    }

    std::ostringstream xml;
    xml << "<mujoco model=\"" << cModelName << "\">\n";
    xml << "  <compiler angle=\"radian\" autolimits=\"true\"/>\n";
    const auto *settings = dynamic_cast<const PhMujocoSettingsResource *>(
        snapshot.world.settings.get());
    if (settings && settings->memoryMegabytes() > 0)
      xml << "  <size memory=\"" << settings->memoryMegabytes() << "M\"/>\n";
    // The timestep is overridden per-step (see step()). Integrator and solver
    // are stated here, not only set on the compiled model: MuJoCo checks them
    // against the flexes while compiling, and a model it refuses is a world
    // with nothing in it.
    static constexpr const char *integratorNames[] = {
        "Euler", "RK4", "implicit", "implicitfast", "discrete"};
    static constexpr const char *solverNames[] = {"PGS", "CG", "Newton"};
    xml << "  <option timestep=\"0.002\" gravity=\""
        << vec3(toMujoco(snapshot.world.gravity)) << "\" integrator=\""
        << integratorNames[resolveIntegrator(snapshot)] << "\"";
    if (settings)
      xml << " solver=\"" << solverNames[resolveSolver(*settings, snapshot)]
          << "\"";
    // Density and viscosity are independent: a model may set viscosity alone
    // (active_adhesion damps the hanging sphere with viscosity="1" and no
    // density). Emit each when present.
    if (snapshot.world.fluidDensity > 0.0f)
      xml << " density=\"" << std::setprecision(9)
          << snapshot.world.fluidDensity << "\"";
    if (snapshot.world.fluidViscosity > 0.0f)
      xml << " viscosity=\"" << std::setprecision(9)
          << snapshot.world.fluidViscosity << "\"";
    if (snapshot.world.fluidVelocity.squaredNorm() > 0.0f)
      xml << " wind=\"" << vec3(toMujoco(snapshot.world.fluidVelocity)) << "\"";
    xml << "/>\n";

    // Every plugin instance the scene rides, declared before anything names
    // it. Descriptions sharing a settings resource share the instance.
    pluginNames.clear();
    sdfMeshNamesByPlugin.clear();
    sdfGeoms.clear();
    std::map<std::string, std::vector<const PhMujocoPluginSettingsResource *>>
        instancesByPlugin;
    const auto declarePlugin =
        [&](const std::shared_ptr<PhPhysicsSettingsResource> &settings) {
          const auto *plugin = pluginOf(settings);
          if (!plugin || pluginNames.count(plugin))
            return;
          pluginNames[plugin] =
              safeName("plugin", static_cast<int>(pluginNames.size()));
          instancesByPlugin[plugin->plugin()].push_back(plugin);
        };
    for (const auto &body : snapshot.bodies)
      declarePlugin(body.settings);
    for (const auto &collider : snapshot.colliders)
      declarePlugin(collider.settings);
    for (const auto &actuator : snapshot.actuators)
      declarePlugin(actuator.settings);
    if (!instancesByPlugin.empty()) {
      xml << "  <extension>\n";
      for (const auto &[pluginName, instances] : instancesByPlugin) {
        xml << "    <plugin plugin=\"" << xmlEscape(pluginName) << "\">\n";
        for (const auto *plugin : instances) {
          xml << "      <instance name=\"" << pluginNames[plugin] << "\">\n";
          for (const auto &[key, value] : plugin->config())
            xml << "        <config key=\"" << xmlEscape(key) << "\" value=\""
                << xmlEscape(value) << "\"/>\n";
          xml << "      </instance>\n";
        }
        xml << "    </plugin>\n";
      }
      xml << "  </extension>\n";
    }

    // Mesh-backed shapes become <asset> meshes; MuJoCo builds the convex hull
    // from the vertices, which is what makes a mesh collider follow the actual
    // geometry instead of a bounding box.
    meshNamesByShapeId.clear();
    meshDataByName.clear();
    groundNamesByShapeId.clear();
    tactileMeshNamesBySensorId.clear();
    tactileGeomNamesBySensorId.clear();
    tactileSensorNamesById.clear();
    std::ostringstream assets;
    // A collider whose shape is a plugin's field has the plugin generate its
    // mesh, so the vertices it carries are not compiled a second time.
    std::unordered_set<std::string> hullShapeIds;
    for (const auto &collider : snapshot.colliders) {
      const auto *plugin = pluginOf(collider.settings);
      if (!plugin) {
        hullShapeIds.insert(collider.shapeId);
        continue;
      }
      auto &meshName = sdfMeshNamesByPlugin[plugin];
      if (!meshName.empty())
        continue;
      meshName = safeName("sdf", static_cast<int>(sdfMeshNamesByPlugin.size()));
      assets << "    <mesh name=\"" << meshName << "\"><plugin instance=\""
             << pluginNames[plugin] << "\"/></mesh>\n";
    }
    for (const auto &[shapeId, shape] : shapesById) {
      if (!usesMeshGeometry(shape.type) || !shape.mesh ||
          !shape.mesh->isValid() || !hullShapeIds.count(shapeId))
        continue;
      const std::string meshName =
          safeName("mesh", static_cast<int>(meshNamesByShapeId.size()));
      MeshData &mesh = meshDataByName[meshName];
      const auto *vertices = reinterpret_cast<const PhMesh3d::Vertex *>(
          shape.mesh->vertexData().data());
      const uint32_t count = shape.mesh->vertexCount();
      mesh.vertices.reserve(static_cast<size_t>(count) * 3);
      for (uint32_t i = 0; i < count; ++i) {
        const PhVector3f p = toMujoco(vertices[i].position);
        mesh.vertices.insert(mesh.vertices.end(), {p.x(), p.y(), p.z()});
      }
      // A hull needs only the points. A surface is its faces, without which
      // MuJoCo would take the distance to the hull instead.
      if (shape.type == PhCollisionShapeType::TriangleMesh &&
          shape.mesh->indexCount() >= 3) {
        const auto *data =
            reinterpret_cast<const uint32_t *>(shape.mesh->indexData().data());
        for (const uint32_t index : rewound(
                 std::vector<uint32_t>(data, data + shape.mesh->indexCount()),
                 3))
          mesh.faces.push_back(static_cast<int>(index));
      }
      // The numbers go to the spec as they are (attachMeshData): written out
      // as text and read back, a detailed mesh cost MuJoCo more than its
      // whole simulation. Only a dump of the model spells them out, so it
      // still loads on its own.
      assets << "    <mesh name=\"" << xmlEscape(meshName) << '"';
      if (dumpingXml()) {
        assets << " vertex=\"" << std::setprecision(9);
        for (size_t i = 0; i < mesh.vertices.size(); ++i)
          assets << (i ? " " : "") << mesh.vertices[i];
        assets << '"';
        if (!mesh.faces.empty()) {
          assets << " face=\"";
          for (size_t i = 0; i < mesh.faces.size(); ++i)
            assets << (i ? " " : "") << mesh.faces[i];
          assets << '"';
        }
      }
      assets << "/>\n";
      meshNamesByShapeId[shapeId] = meshName;
    }
    for (const auto &[shapeId, shape] : shapesById) {
      if (shape.type != PhCollisionShapeType::HeightField || !shape.heights ||
          !hullShapeIds.count(shapeId))
        continue;
      const PhHeightField &ground = *shape.heights;
      const std::string name =
          safeName("ground", static_cast<int>(groundNamesByShapeId.size()));
      groundNamesByShapeId[shapeId] = name;
      const float rise = groundRise(ground);
      // How high it is, and how thick below that: what gets into it comes out
      // of the top.
      assets << "    <hfield name=\"" << name << "\" ncol=\"" << ground.columns
             << "\" nrow=\"" << ground.rows << "\" size=\""
             << std::setprecision(9) << ground.half.x() << ' '
             << ground.half.y() << ' ' << rise << ' ' << std::max(rise, 1.0f)
             << '"';
      // Level until the model is made (writeGrounds); a dump spells it out.
      if (dumpingXml()) {
        assets << " elevation=\"";
        // In XML the first row is the farthest, as of a picture.
        for (uint32_t row = ground.rows; row-- > 0;)
          for (uint32_t column = 0; column < ground.columns; ++column)
            assets << ground.values[size_t{row} * ground.columns + column]
                   << ' ';
        assets << '"';
      }
      assets << "/>\n";
    }
    for (const auto &sensor : snapshot.tactileSensors) {
      if (sensor.positions.empty())
        continue;
      const std::string meshName = safeName(
          "tactile_mesh", static_cast<int>(tactileMeshNamesBySensorId.size()));
      assets << "    <mesh name=\"" << xmlEscape(meshName)
             << "\" inertia=\"shell\" vertex=\"";
      for (size_t i = 0; i < sensor.positions.size(); ++i)
        assets << (i ? " " : "") << vec3(toMujoco(sensor.positions[i]));
      if (sensor.normals.size() == sensor.positions.size()) {
        assets << "\" normal=\"";
        const bool hasFrame =
            sensor.tangent1.size() == sensor.positions.size() &&
            sensor.tangent2.size() == sensor.positions.size();
        for (size_t i = 0; i < sensor.normals.size(); ++i) {
          if (i)
            assets << ' ';
          assets << vec3(toMujoco(sensor.normals[i]));
          if (hasFrame)
            assets << ' ' << vec3(toMujoco(sensor.tangent1[i])) << ' '
                   << vec3(toMujoco(sensor.tangent2[i]));
        }
      }
      if (!sensor.triangles.empty()) {
        assets << "\" face=\"";
        const auto triangles = rewound(sensor.triangles, 3);
        for (size_t i = 0; i < triangles.size(); ++i)
          assets << (i ? " " : "") << triangles[i];
      }
      assets << "\"/>\n";
      tactileMeshNamesBySensorId[sensor.sensorId] = meshName;
      tactileGeomNamesBySensorId[sensor.sensorId] = safeName(
          "tactile_geom", static_cast<int>(tactileGeomNamesBySensorId.size()));
      tactileSensorNamesById[sensor.sensorId] =
          safeName("tactile", static_cast<int>(tactileSensorNamesById.size()));
    }
    if (!meshNamesByShapeId.empty() || !groundNamesByShapeId.empty() ||
        !tactileMeshNamesBySensorId.empty() || !sdfMeshNamesByPlugin.empty())
      xml << "  <asset>\n" << assets.str() << "  </asset>\n";

    xml << "  <worldbody>\n";

    int bodyIndex = 0;
    int geomIndex = 0;
    int jointIndex = 0;
    int deformableIndex = 0;

    deformableNamesById.clear();
    std::unordered_map<std::string,
                       std::vector<const PhPhysicsDeformableDesc *>>
        radialDeformablesByBody;
    std::unordered_map<std::string, uint32_t> radialHostVertexByDeformable;
    std::unordered_map<std::string,
                       std::vector<const PhPhysicsDeformableDesc *>>
        pinnedDeformablesByBody;
    std::unordered_map<std::string, std::string> pinHostByDeformable;
    for (const auto &deformable : snapshot.deformables) {
      const int elementSize = std::clamp(deformable.dimension, 1, 3) + 1;
      if (deformable.vertices.empty() ||
          deformable.elements.size() % static_cast<size_t>(elementSize) != 0)
        continue;
      const std::string name = safeName("flex", deformableIndex++);
      deformableNamesById[deformable.deformableId] = name;

      if (deformable.dof == PhPhysicsDeformableDof::Radial) {
        const auto host =
            std::ranges::find_if(deformable.pins, [&](const auto &pin) {
              return pin.vertex == 0 && bodyById.count(pin.bodyId) > 0;
            });
        if (host != deformable.pins.end()) {
          radialDeformablesByBody[host->bodyId].push_back(&deformable);
          radialHostVertexByDeformable[deformable.deformableId] = host->vertex;
        }
      }
      if (!deformable.controlPins.empty()) {
        // Only the welded control points ride a body; the soft ones are
        // pulled to theirs by an equality wherever the flex is.
        const std::string *hostId = nullptr;
        bool commonHost = true;
        for (const auto &pin : deformable.controlPins) {
          if (isSoftControlPin(deformable, pin.controlPoint))
            continue;
          if (!hostId)
            hostId = &pin.bodyId;
          commonHost = commonHost && pin.bodyId == *hostId;
        }
        if (hostId && commonHost && !hostId->empty() &&
            bodyById.count(*hostId) > 0) {
          pinnedDeformablesByBody[*hostId].push_back(&deformable);
          pinHostByDeformable[deformable.deformableId] = *hostId;
        }
      } else if (deformable.dof != PhPhysicsDeformableDof::Radial &&
                 !needsVertexBodies(deformable)) {
        // A vertex welded to a body rides it with no freedom of its own, and
        // MJCF can only say that from inside the body.
        const std::string *hostId = nullptr;
        bool commonHost = true;
        for (const auto &pin : deformable.pins) {
          if (isSoftPin(deformable, pin.vertex))
            continue;
          if (!hostId)
            hostId = &pin.bodyId;
          commonHost = commonHost && pin.bodyId == *hostId;
        }
        if (hostId && commonHost && bodyById.count(*hostId) > 0) {
          pinnedDeformablesByBody[*hostId].push_back(&deformable);
          pinHostByDeformable[deformable.deformableId] = *hostId;
        }
      }
    }

    const auto emitFlexContact = [&](const PhPhysicsDeformableDesc &deformable,
                                     const std::string &indent) {
      xml << indent << "  <contact contype=\"" << (deformable.layer & 0x7fffu)
          << "\" conaffinity=\"" << (deformable.mask & 0x7fffu)
          << "\" condim=\"" << deformable.contactDimensions << "\" friction=\""
          << vec3(deformable.friction) << "\" solref=\""
          << deformable.contactSolref[0] << ' ' << deformable.contactSolref[1]
          << "\" solimp=\"";
      for (size_t i = 0; i < deformable.contactSolimp.size(); ++i)
        xml << (i ? " " : "") << deformable.contactSolimp[i];
      xml << "\" margin=\"" << deformable.contactMargin << "\" gap=\""
          << deformable.contactGap << "\" priority=\""
          << deformable.contactPriority << "\" selfcollide=\""
          << selfCollisionName(deformable.selfCollision) << "\"";
      if (deformable.intersectionFreeContact)
        xml << " ipc=\"true\"";
      if (deformable.adhesion > 0.0f)
        xml << " adhesion=\"" << deformable.adhesion << "\" adhesionside=\""
            << adhesionSideName(deformable.adhesionSide) << "\"";
      xml << "/>\n";
    };
    const auto emitFlexElasticity =
        [&](const PhPhysicsDeformableDesc &deformable,
            const std::string &indent) {
          if (deformable.young > 0.0f || deformable.elasticDamping > 0.0f) {
            xml << indent << "  <elasticity young=\"" << deformable.young
                << "\" poisson=\"" << deformable.poisson << "\" thickness=\""
                << deformable.thickness << "\" damping=\""
                << deformable.elasticDamping << "\" elastic2d=\""
                << elastic2dName(deformable.elastic2d);
            if (deformable.section == PhPhysicsDeformableSection::Box)
              xml << "\" section=\"box\" sectionsize=\""
                  << deformable.sectionSize.x() << ' '
                  << deformable.sectionSize.y();
            if (deformable.shear > 0.0f)
              xml << "\" shear=\"" << deformable.shear;
            // Both thresholds, as compiled: one value alone would be read as
            // the bending one too on a 2D shell.
            if (deformable.yieldStrain.x() > 0.0f ||
                deformable.yieldStrain.y() > 0.0f)
              xml << "\" yield=\"" << deformable.yieldStrain.x() << ' '
                  << deformable.yieldStrain.y();
            xml << "\"/>\n";
          }
        };

    // The discrete integrator has no edge springs: since MuJoCo 4 it raises a
    // fatal error from mj_step for a flex that states one, which would take
    // the process down. Where discrete is what runs, they are left out.
    const bool edgeSpringsAllowed =
        resolveIntegrator(snapshot) != mjINT_DISCRETE;
    const auto edgeSpring = [&](const PhPhysicsDeformableDesc &deformable) {
      std::ostringstream attributes;
      attributes << std::setprecision(9);
      if (edgeSpringsAllowed) {
        attributes << " stiffness=\"" << deformable.edgeStiffness
                   << "\" damping=\"" << deformable.edgeDamping << "\"";
      } else if (deformable.edgeStiffness > 0.0f ||
                 deformable.edgeDamping > 0.0f) {
        PH_LOG_WARN("MuJoCo world: deformable '{}' drops its edge stiffness "
                    "and damping, which the discrete integrator does not "
                    "support; use elasticity or an edge equality instead",
                    deformable.nodeId);
      }
      return attributes.str();
    };

    const auto emitDeformable = [&](const PhPhysicsDeformableDesc &deformable,
                                    const PhPhysicsBodyDesc *host,
                                    const std::string &indent) {
      const auto nameIt = deformableNamesById.find(deformable.deformableId);
      if (nameIt == deformableNamesById.end())
        return;
      std::vector<PhVector3f> points;
      points.reserve(deformable.vertices.size());
      PhMatrix4f toHost = PhMatrix4f::Identity();
      if (host)
        toHost = host->worldTransform.toMatrix().inverse();
      for (const auto &vertex : deformable.vertices) {
        const PhVector4f world(
            deformable.worldTransform.toMatrix() *
            PhVector4f(vertex.x(), vertex.y(), vertex.z(), 1.0f));
        const PhVector4f point(toHost * world);
        points.push_back(toMujoco({point.x(), point.y(), point.z()}));
      }
      // The authored mass is what the free nodes weigh together: MuJoCo gives
      // none of it to a pinned node, so it is stated as it was read.
      xml << indent << "<flexcomp name=\"" << xmlEscape(nameIt->second)
          << "\" type=\"direct\" dim=\"" << deformable.dimension << "\" dof=\""
          << deformableDofName(deformable) << "\" radius=\""
          << std::setprecision(9) << std::max(0.0f, deformable.radius)
          << "\" mass=\"" << std::max(0.000001f, deformable.mass) << "\"";
      if (deformable.cellCount != PhVector3i(1, 1, 1))
        xml << " cellcount=\"" << deformable.cellCount.x() << ' '
            << deformable.cellCount.z() << ' ' << deformable.cellCount.y()
            << "\"";
      xml << " point=\"";
      for (size_t i = 0; i < points.size(); ++i) {
        if (i)
          xml << ' ';
        xml << points[i].x() << ' ' << points[i].y() << ' ' << points[i].z();
      }
      xml << "\" element=\"";
      const auto elements =
          rewound(deformable.elements, deformable.dimension + 1);
      for (size_t i = 0; i < elements.size(); ++i)
        xml << (i ? " " : "") << elements[i];
      xml << "\">\n";
      emitFlexContact(deformable, indent);
      xml << indent << "  <edge equality=\""
          << deformableEqualityName(deformable.equality) << "\" solref=\""
          << deformable.edgeSolref[0] << ' ' << deformable.edgeSolref[1]
          << "\" solimp=\"";
      for (size_t i = 0; i < deformable.edgeSolimp.size(); ++i)
        xml << (i ? " " : "") << deformable.edgeSolimp[i];
      xml << "\"" << edgeSpring(deformable) << "/>\n";
      emitFlexElasticity(deformable, indent);
      if (host) {
        for (const auto &pin : deformable.controlPins)
          if (pin.bodyId == host->bodyId &&
              !isSoftControlPin(deformable, pin.controlPoint))
            xml << indent << "  <pin id=\"" << pin.controlPoint << "\"/>\n";
        if (deformable.controlPins.empty())
          for (const auto &pin : deformable.pins)
            if (pin.bodyId == host->bodyId &&
                !isSoftPin(deformable, pin.vertex))
              xml << indent << "  <pin id=\"" << pin.vertex << "\"/>\n";
      } else {
        // Emitted in the worldbody, so a <pin> holds a control point to the
        // world, as the model's own did.
        for (const auto &pin : deformable.controlPins)
          if (pin.bodyId.empty() &&
              !isSoftControlPin(deformable, pin.controlPoint))
            xml << indent << "  <pin id=\"" << pin.controlPoint << "\"/>\n";
      }
      // An interpolated flexcomp's <pin id> names a node (MuJoCo 4 rejects one
      // past the last); its fixed vertices are for backends without nodes, and
      // its control pins already say what holds it.
      if (!isInterpolated(deformable))
        for (uint32_t vertex : deformable.fixedVertices)
          if (vertex < deformable.vertices.size() &&
              !isSoftPin(deformable, vertex))
            xml << indent << "  <pin id=\"" << vertex << "\"/>\n";
      xml << indent << "</flexcomp>\n";
    };

    // The long way (see needsVertexBodies): the bodies of the free vertices
    // here, the <flex> that ties every vertex to a body after the worldbody.
    const auto worldPoint = [](const PhPhysicsDeformableDesc &deformable,
                               uint32_t vertex) {
      const auto &local = deformable.vertices[vertex];
      const PhVector4f world(deformable.worldTransform.toMatrix() *
                             PhVector4f(local.x(), local.y(), local.z(), 1.0f));
      return toMujoco(PhVector3f(world.x(), world.y(), world.z()));
    };
    const auto emitVertexBodies = [&](const PhPhysicsDeformableDesc &deformable,
                                      const std::string &name) {
      const float mass = std::max(deformable.mass, 0.000001f) /
                         static_cast<float>(deformable.vertices.size());
      for (uint32_t vertex = 0; vertex < deformable.vertices.size(); ++vertex) {
        if (weldedPin(deformable, vertex) || weldedToWorld(deformable, vertex))
          continue;
        xml << "    <body name=\"" << xmlEscape(name) << '_' << vertex
            << "\" pos=\"" << vec3(worldPoint(deformable, vertex)) << "\">\n"
            << "      <inertial pos=\"0 0 0\" mass=\"" << std::setprecision(9)
            << mass << "\" diaginertia=\"1e-10 1e-10 1e-10\"/>\n";
        for (const char *axis : {"1 0 0", "0 1 0", "0 0 1"})
          xml << "      <joint type=\"slide\" axis=\"" << axis << "\"/>\n";
        xml << "    </body>\n";
      }
    };

    std::vector<const PhPhysicsDeformableDesc *> vertexBodyDeformables;
    for (const auto &deformable : snapshot.deformables) {
      const auto name = deformableNamesById.find(deformable.deformableId);
      if (name == deformableNamesById.end() ||
          radialHostVertexByDeformable.count(deformable.deformableId) ||
          pinHostByDeformable.count(deformable.deformableId))
        continue;
      if (needsVertexBodies(deformable)) {
        emitVertexBodies(deformable, name->second);
        vertexBodyDeformables.push_back(&deformable);
      } else {
        emitDeformable(deformable, nullptr, "    ");
      }
    }

    std::function<void(const PhPhysicsBodyDesc &, const PhPhysicsBodyDesc *,
                       const std::string &)>
        emitBody = [&](const PhPhysicsBodyDesc &body,
                       const PhPhysicsBodyDesc *parent,
                       const std::string &indent) {
          // Pose relative to the parent body (world pose for roots). The
          // Y-up<->Z-up basis change cancels out in this relative transform,
          // and native joint axes compose correctly through the world
          // orientation.
          PhTransformf local = body.worldTransform;
          if (parent)
            local = PhTransformf(parent->worldTransform.toMatrix().inverse() *
                                 body.worldTransform.toMatrix());

          const auto bodyName = safeName("body", bodyIndex++);
          bodyNamesById[body.bodyId] = bodyName;
          xml << indent << "<body name=\"" << xmlEscape(bodyName) << "\" pos=\""
              << vec3(toMujoco(local.position())) << "\" quat=\""
              << quat(toMujoco(local.rotation())) << "\"";
          if (body.motion == PhPhysicsBodyMotion::Kinematic)
            xml << " mocap=\"true\"";
          const float gravcomp = upliftOf(body);
          if (gravcomp != 0.0f)
            xml << " gravcomp=\"" << std::setprecision(9) << gravcomp << "\"";
          // The policy belongs to a kinematic tree, so its root states it.
          if (startsAsleep(body) && !parent)
            xml << " sleep=\"init\"";
          xml << ">\n";
          if (const auto *plugin = pluginOf(body.settings))
            xml << indent << "  <plugin instance=\"" << pluginNames[plugin]
                << "\"/>\n";

          // Articulation joints if any, else a freejoint for a free-floating
          // dynamic body.
          auto jit = jointsByChild.find(body.bodyId);
          if (jit != jointsByChild.end() && !jit->second.empty()) {
            for (const auto *j : jit->second) {
              if (isWeld(j->type))
                continue; // welded: no degree of freedom to emit
              const auto jointName = safeName("joint", jointIndex++);
              jointNamesById[j->jointId] = jointName;
              xml << indent << "  <joint name=\"" << xmlEscape(jointName)
                  << "\" type=\"" << jointTypeName(j->type) << "\" pos=\""
                  << vec3(toMujoco(j->anchor)) << "\"";
              if (j->type != PhPhysicsJointType::Ball)
                xml << " axis=\""
                    << vec3(j->type == PhPhysicsJointType::Slider
                                ? toMujoco(j->axis)
                                : toMujocoAxial(j->axis))
                    << "\"";
              // It has one limit for a ball, whichever way that turns.
              if (j->type == PhPhysicsJointType::Ball && j->swingLimit > 0.0f)
                xml << " range=\"0 " << std::setprecision(9) << j->swingLimit
                    << "\" limited=\"true\"";
              else if (j->lowerLimit != 0.0f || j->upperLimit != 0.0f)
                xml << " range=\"" << std::setprecision(9) << j->lowerLimit
                    << ' ' << j->upperLimit << "\" limited=\"true\"";
              // Emitted only when set, so an unauthored joint keeps MuJoCo's
              // defaults rather than being pinned to zero.
              if (j->damping != 0.0f)
                xml << " damping=\"" << std::setprecision(9) << j->damping
                    << "\"";
              if (j->stiffness != 0.0f)
                xml << " stiffness=\"" << std::setprecision(9) << j->stiffness
                    << "\" springref=\"" << j->springReference << "\"";
              if (j->springYield > 0.0f)
                xml << " springyield=\"" << std::setprecision(9)
                    << j->springYield << "\"";
              if (j->armature != 0.0f)
                xml << " armature=\"" << std::setprecision(9) << j->armature
                    << "\"";
              if (j->frictionLoss != 0.0f)
                xml << " frictionloss=\"" << std::setprecision(9)
                    << j->frictionLoss << "\"";
              xml << limitSolver(j->settings.get()) << "/>\n";
            }
          } else if (body.motion == PhPhysicsBodyMotion::Dynamic) {
            xml << indent << "  <freejoint/>\n";
          }

          // An explicit mass distribution replaces the one MuJoCo would infer
          // from the geoms; without one, a movable body still needs some
          // inertia to compile when it has no geometry at all.
          const bool hasInertia = emitInertia(xml, body, indent);

          const bool hasGeom = emitGeoms(xml, body, indent, geomIndex);
          // The ellipsoid a body flies as, when that is not what it collides
          // as. It touches nothing and weighs nothing.
          if (hasFluidEllipsoid(body))
            xml << indent << "  <geom type=\"ellipsoid\" size=\""
                << std::setprecision(9) << body.fluidSemiAxes.x() << ' '
                << body.fluidSemiAxes.z() << ' ' << body.fluidSemiAxes.y()
                << "\" pos=\"" << vec3(toMujoco(body.fluidCenter))
                << "\" quat=\"" << quat(toMujoco(body.fluidRotation))
                << "\" contype=\"0\" conaffinity=\"0\" mass=\"0\""
                << fluidShape(body) << "/>\n";
          if (auto sensors = tactileSensorsByBodyId.find(body.bodyId);
              sensors != tactileSensorsByBodyId.end()) {
            for (const auto &sensor : sensors->second) {
              auto mesh = tactileMeshNamesBySensorId.find(sensor.sensorId);
              auto geom = tactileGeomNamesBySensorId.find(sensor.sensorId);
              if (mesh == tactileMeshNamesBySensorId.end() ||
                  geom == tactileGeomNamesBySensorId.end())
                continue;
              xml << indent << "  <geom name=\"" << xmlEscape(geom->second)
                  << "\" type=\"sphere\" size=\"0.001\" pos=\""
                  << vec3(toMujoco(sensor.localTransform.position()))
                  << "\" quat=\""
                  << quat(toMujoco(sensor.localTransform.rotation()))
                  << "\" contype=\"0\" conaffinity=\"0\" mass=\"0\"/>\n";
            }
          }
          if (!hasGeom && !hasInertia &&
              body.motion == PhPhysicsBodyMotion::Dynamic)
            xml << indent << "  <inertial pos=\"0 0 0\" mass=\""
                << std::max(body.mass, 0.001f)
                << "\" diaginertia=\"0.001 0.001 0.001\"/>\n";

          if (const auto flexes = radialDeformablesByBody.find(body.bodyId);
              flexes != radialDeformablesByBody.end())
            for (const auto *deformable : flexes->second)
              emitDeformable(*deformable, &body, indent + "  ");
          if (const auto flexes = pinnedDeformablesByBody.find(body.bodyId);
              flexes != pinnedDeformablesByBody.end())
            for (const auto *deformable : flexes->second)
              emitDeformable(*deformable, &body, indent + "  ");

          if (auto sit = sitesByBody.find(body.bodyId);
              sit != sitesByBody.end())
            for (const auto &site : sit->second) {
              xml << indent << "  <site name=\"" << xmlEscape(site.name)
                  << "\" pos=\"" << vec3(toMujoco(site.position)) << "\"";
              if (site.oriented)
                xml << " zaxis=\"" << vec3(toMujoco(site.zAxis)) << "\"";
              if (site.framed)
                xml << " quat=\"" << quat(toMujoco(site.rotation)) << "\"";
              xml << " size=\"0.005\"/>\n";
            }

          if (auto childIt = childrenByParent.find(body.bodyId);
              childIt != childrenByParent.end())
            for (const auto &childId : childIt->second)
              emitBody(*bodyById[childId], &body, indent + "  ");

          xml << indent << "</body>\n";
        };

    for (const auto &body : snapshot.bodies) {
      if (parentOf.count(body.bodyId))
        continue; // emitted as another body's child
      const bool hasCollider = collidersByBodyId.count(body.bodyId) > 0;
      const bool hasChildren = childrenByParent.count(body.bodyId) > 0;
      // A body carrying a tendon site must be emitted even when it has no
      // geometry of its own -- a world-anchored pulley/hook site lives on the
      // static world body, and dropping it leaves the tendon referencing a site
      // that was never declared.
      const bool hasSites = sitesByBody.count(body.bodyId) > 0;
      const bool hasSensors = tactileSensorsByBodyId.count(body.bodyId) > 0;
      // Nor can a flex pinned inside it be said anywhere else.
      const bool hasDeformables =
          pinnedDeformablesByBody.count(body.bodyId) > 0 ||
          radialDeformablesByBody.count(body.bodyId) > 0;
      if (!hasCollider && !hasChildren && !hasSites && !hasSensors &&
          !hasDeformables && body.motion == PhPhysicsBodyMotion::Static)
        continue; // nothing to contribute
      emitBody(body, nullptr, "    ");
    }

    xml << "  </worldbody>\n";

    if (!vertexBodyDeformables.empty()) {
      xml << "  <deformable>\n";
      for (const auto *deformable : vertexBodyDeformables) {
        const std::string &name =
            deformableNamesById.at(deformable->deformableId);
        std::ostringstream bodies;
        std::ostringstream offsets;
        offsets << std::setprecision(9);
        for (uint32_t vertex = 0; vertex < deformable->vertices.size();
             ++vertex) {
          // A welded vertex sits on the body it is welded to, at its anchor
          // there; a free one is the origin of its own body.
          PhVector3f offset = PhVector3f::Zero();
          if (const auto *pin = weldedPin(*deformable, vertex)) {
            const auto host = bodyNamesById.find(pin->bodyId);
            bodies << ' '
                   << (host == bodyNamesById.end() ? "world" : host->second);
            offset = host == bodyNamesById.end()
                         ? worldPoint(*deformable, vertex)
                         : toMujoco(pin->localAnchor);
          } else if (weldedToWorld(*deformable, vertex)) {
            bodies << " world";
            offset = worldPoint(*deformable, vertex);
          } else {
            bodies << ' ' << name << '_' << vertex;
          }
          offsets << ' ' << vec3(offset);
        }
        xml << "    <flex name=\"" << xmlEscape(name) << "\" dim=\""
            << deformable->dimension << "\" radius=\"" << std::setprecision(9)
            << std::max(0.0f, deformable->radius) << "\" body=\""
            << xmlEscape(bodies.str().substr(1)) << "\" vertex=\""
            << offsets.str().substr(1) << "\" element=\"";
        const auto elements =
            rewound(deformable->elements, deformable->dimension + 1);
        for (size_t i = 0; i < elements.size(); ++i)
          xml << (i ? " " : "") << elements[i];
        xml << "\">\n";
        emitFlexContact(*deformable, "    ");
        xml << "      <edge" << edgeSpring(*deformable) << "/>\n";
        emitFlexElasticity(*deformable, "    ");
        xml << "    </flex>\n";
      }
      xml << "  </deformable>\n";
    }

    bool wroteContactHeader = false;
    for (const auto &body : snapshot.bodies) {
      const auto first = bodyNamesById.find(body.bodyId);
      for (const auto &excluded : body.collisionExclusions) {
        const auto second = bodyNamesById.find(excluded);
        if (first == bodyNamesById.end() || second == bodyNamesById.end())
          continue;
        if (!wroteContactHeader)
          xml << "  <contact>\n";
        wroteContactHeader = true;
        xml << "    <exclude body1=\"" << xmlEscape(first->second)
            << "\" body2=\"" << xmlEscape(second->second) << "\"/>\n";
      }
    }
    if (wroteContactHeader)
      xml << "  </contact>\n";

    // Joint couplings become <equality><joint> (after worldbody so the joints
    // are already named; before <tendon> per MJCF section order). A coupling
    // whose first joint was not emitted (a free joint) is dropped.
    bool wroteEqualityHeader = false;
    const auto named = [&](const std::string &key) {
      const std::string name =
          safeName("equality", static_cast<int>(equalityNamesById.size()));
      return equalityNamesById.emplace(key, name).second
                 ? " name=\"" + name + "\""
                 : std::string();
    };
    // Of a pin: another one where the vertices are others.
    const auto namedPin = [&](const PhPhysicsDeformableDesc &deformable,
                              const char *kind, uint32_t index) {
      return named(deformable.deformableId + kind + std::to_string(index) +
                   '#' + std::to_string(placesById[deformable.deformableId]));
    };
    for (const auto &deformable : snapshot.deformables) {
      const auto name = deformableNamesById.find(deformable.deformableId);
      if (name == deformableNamesById.end())
        continue;
      const auto host = pinHostByDeformable.find(deformable.deformableId);
      const auto writeEqualityHeader = [&] {
        if (!wroteEqualityHeader)
          xml << "  <equality>\n";
        wroteEqualityHeader = true;
      };
      // <flexcomp> states its edge equality itself; a <flex> has it here.
      if (needsVertexBodies(deformable) &&
          deformable.equality == PhPhysicsDeformableEquality::Edge) {
        writeEqualityHeader();
        xml << "    <flex flex=\"" << xmlEscape(name->second) << "\" solref=\""
            << deformable.edgeSolref[0] << ' ' << deformable.edgeSolref[1]
            << "\" solimp=\"";
        for (size_t i = 0; i < deformable.edgeSolimp.size(); ++i)
          xml << (i ? " " : "") << deformable.edgeSolimp[i];
        xml << "\"/>\n";
      }
      // A vertex an equality holds to the world keeps its freedom; the
      // constraint is what brings it back.
      for (uint32_t vertex : deformable.fixedVertices) {
        if (vertex >= deformable.vertices.size() ||
            !isSoftPin(deformable, vertex))
          continue;
        writeEqualityHeader();
        xml << "    <connect" << namedPin(deformable, ":fixed", vertex)
            << " body1=\"" << xmlEscape(name->second) << '_' << vertex
            << "\" anchor=\"0 0 0\"" << softPinSolver(deformable) << "/>\n";
      }
      for (const auto &pin : deformable.controlPins) {
        const bool soft = isSoftControlPin(deformable, pin.controlPoint);
        // Welded onto the body the flex was emitted inside, or onto the world
        // it was emitted in: a <pin> said it.
        if (!soft && (host != pinHostByDeformable.end() || pin.bodyId.empty()))
          continue;
        const std::string control =
            controlBodyName(name->second, deformable, pin.controlPoint);
        if (control.empty())
          continue;
        std::string target;
        if (!pin.bodyId.empty()) {
          auto body = bodyNamesById.find(pin.bodyId);
          if (body == bodyNamesById.end())
            continue;
          target = body->second;
        }
        if (!wroteEqualityHeader) {
          xml << "  <equality>\n";
          wroteEqualityHeader = true;
        }
        xml << "    <connect"
            << namedPin(deformable, ":control", pin.controlPoint) << " body1=\""
            << xmlEscape(control) << "\"";
        if (!target.empty())
          xml << " body2=\"" << xmlEscape(target) << "\"";
        xml << " anchor=\"0 0 0\"" << (soft ? softPinSolver(deformable) : "")
            << "/>\n";
      }
      if (deformable.controlPins.empty()) {
        for (const auto &pin : deformable.pins) {
          if (pin.vertex >= deformable.vertices.size())
            continue;
          const auto radialHost =
              radialHostVertexByDeformable.find(deformable.deformableId);
          if (radialHost != radialHostVertexByDeformable.end() &&
              radialHost->second == pin.vertex)
            continue;
          // Welded onto the body the flex was emitted inside, or onto a body
          // its <flex> names: already said.
          if (!isSoftPin(deformable, pin.vertex) &&
              (needsVertexBodies(deformable) ||
               (host != pinHostByDeformable.end() &&
                pin.bodyId == host->second)))
            continue;
          auto body = bodyNamesById.find(pin.bodyId);
          if (body == bodyNamesById.end())
            continue;
          writeEqualityHeader();
          xml << "    <connect" << namedPin(deformable, ":pin", pin.vertex)
              << " body1=\"" << xmlEscape(name->second) << '_' << pin.vertex
              << "\" body2=\"" << xmlEscape(body->second)
              << "\" anchor=\"0 0 0\""
              << (isSoftPin(deformable, pin.vertex) ? softPinSolver(deformable)
                                                    : "")
              << "/>\n";
        }
      }
    }
    // Only a shared point and a rigid attachment have an equality form.
    for (const auto *joint : loopJoints) {
      const auto body = bodyNamesById.find(joint->bodyId);
      const bool point = joint->type == PhPhysicsJointType::Ball;
      if (body == bodyNamesById.end() || (!point && !isWeld(joint->type)))
        continue;
      if (!wroteEqualityHeader) {
        xml << "  <equality>\n";
        wroteEqualityHeader = true;
      }
      xml << "    <" << (point ? "connect" : "weld")
          << named("joint:" + joint->jointId) << " body1=\""
          << xmlEscape(body->second) << "\"";
      if (const auto other = bodyNamesById.find(joint->connectedBodyId);
          other != bodyNamesById.end())
        xml << " body2=\"" << xmlEscape(other->second) << "\"";
      xml << " anchor=\"" << vec3(toMujoco(joint->anchor)) << '"'
          << constraintSolver(joint->settings.get()) << "/>\n";
    }
    for (const auto &coupling : snapshot.jointCouplings) {
      auto j1 = jointNamesById.find(coupling.jointId1);
      if (j1 == jointNamesById.end())
        continue;
      if (!wroteEqualityHeader) {
        xml << "  <equality>\n";
        wroteEqualityHeader = true;
      }
      xml << "    <joint joint1=\"" << xmlEscape(j1->second) << "\"";
      auto j2 = jointNamesById.find(coupling.jointId2);
      if (!coupling.jointId2.empty() && j2 != jointNamesById.end())
        xml << " joint2=\"" << xmlEscape(j2->second) << "\"";
      xml << " polycoef=\"";
      for (int k = 0; k < 5; ++k)
        xml << (k ? " " : "") << std::setprecision(9) << coupling.polycoef[k];
      xml << "\"" << constraintSolver(coupling.settings.get()) << "/>\n";
    }
    if (wroteEqualityHeader)
      xml << "  </equality>\n";

    // Spatial tendons (must appear after worldbody, before actuators).
    if (!tendonEntries.empty() || !fixedTendons.empty()) {
      xml << "  <tendon>\n";
      // Fixed tendons: a weighted sum of joint coordinates. Terms naming a
      // joint that was not emitted (a free joint, say) are dropped, and a
      // tendon left with none is not a constraint at all.
      for (const auto *tn : fixedTendons) {
        std::ostringstream terms;
        int emitted = 0;
        for (const auto &term : tn->jointTerms) {
          auto jn = jointNamesById.find(term.jointId);
          if (jn == jointNamesById.end())
            continue;
          terms << "      <joint joint=\"" << xmlEscape(jn->second)
                << "\" coef=\"" << std::setprecision(9) << term.coefficient
                << "\"/>\n";
          ++emitted;
        }
        if (emitted == 0)
          continue;
        const auto tendonName = safeName("tendon", tendonIndexCounter++);
        tendonNamesById[tn->tendonId] = tendonName;
        xml << "    <fixed name=\"" << xmlEscape(tendonName) << "\"";
        if (tn->minLength != tn->maxLength)
          xml << " range=\"" << std::setprecision(9) << tn->minLength << ' '
              << tn->maxLength << "\" limited=\"true\"";
        xml << tendonSpring(*tn) << ">\n" << terms.str() << "    </fixed>\n";
      }
      for (const auto &te : tendonEntries) {
        // Named so an actuator can drive it.
        const auto tendonName = safeName("tendon", tendonIndexCounter++);
        tendonNamesById[te.desc->tendonId] = tendonName;
        xml << "    <spatial name=\"" << xmlEscape(tendonName) << "\"";
        if (te.desc->minLength != te.desc->maxLength)
          xml << " range=\"" << std::setprecision(9) << te.desc->minLength
              << ' ' << te.desc->maxLength << "\" limited=\"true\"";
        xml << tendonSpring(*te.desc)
            << frictionSolver(te.desc->frictionSettings.get())
            << " tensionref=\""
            << tensionReferenceName(te.desc->tensionReference) << "\">\n";
        // A pulley divisor begins a new branch. Geometry wraps retain the
        // original collider and optional side site.
        for (size_t i = 0; i < te.path.size(); ++i) {
          const auto &entry = te.path[i];
          const auto &attachment = *entry.attachment;
          if (i > 0 && attachment.pulleyDivisor > 0.0f)
            xml << "      <pulley divisor=\"" << std::setprecision(9)
                << attachment.pulleyDivisor << "\"/>\n";
          if (attachment.type != PhPhysicsTendonAttachmentType::Point) {
            auto geom = geomNamesByColliderId.find(attachment.colliderId);
            if (geom == geomNamesByColliderId.end())
              continue;
            xml << "      <geom geom=\"" << xmlEscape(geom->second) << "\"";
            if (attachment.type == PhPhysicsTendonAttachmentType::Spool)
              xml << " turns=\"" << std::setprecision(9) << attachment.turns
                  << "\"";
            else if (!entry.sideSite.empty())
              xml << " sidesite=\"" << xmlEscape(entry.sideSite) << "\"";
            xml << capstanFriction(attachment) << "/>\n";
          } else {
            xml << "      <site site=\"" << xmlEscape(entry.site) << "\""
                << capstanFriction(attachment) << "/>\n";
          }
        }
        xml << "    </spatial>\n";
      }
      xml << "  </tendon>\n";
    }

    // Actuators, driving either a named joint or a named tendon.
    int actIndex = 0;
    bool wroteActuatorHeader = false;
    for (const auto &act : snapshot.actuators) {
      // A wrench acts through a site at its frame, the gear its six
      // components there.
      if (act.target == PhPhysicsActuatorTarget::Wrench) {
        auto site = wrenchSitesByActuatorId.find(act.actuatorId);
        if (site == wrenchSitesByActuatorId.end())
          continue;
        if (!wroteActuatorHeader) {
          xml << "  <actuator>\n";
          wroteActuatorHeader = true;
        }
        const auto actName = safeName("act", actIndex++);
        actuatorNamesById[act.actuatorId] = actName;
        xml << "    <" << actuatorTypeName(act.type) << " name=\""
            << xmlEscape(actName) << "\" site=\"" << xmlEscape(site->second)
            << "\" gear=\"" << vec3(toMujoco(act.forceGear)) << ' '
            << vec3(toMujocoAxial(act.torqueGear)) << "\"";
        if (act.ctrlMin != act.ctrlMax)
          xml << " ctrlrange=\"" << act.ctrlMin << ' ' << act.ctrlMax
              << "\" ctrllimited=\"true\"";
        xml << forceRange(act) << "/>\n";
        continue;
      }
      if (act.target == PhPhysicsActuatorTarget::SliderCrank) {
        auto sites = sliderCrankSitesByActuatorId.find(act.actuatorId);
        if (sites == sliderCrankSitesByActuatorId.end())
          continue;
        if (!wroteActuatorHeader) {
          xml << "  <actuator>\n";
          wroteActuatorHeader = true;
        }
        const auto actName = safeName("act", actIndex++);
        actuatorNamesById[act.actuatorId] = actName;
        xml << "    <"
            << (needsGeneralForm(act) ? "general" : actuatorTypeName(act.type))
            << " name=\"" << xmlEscape(actName) << "\" cranksite=\""
            << xmlEscape(sites->second.crank) << "\" slidersite=\""
            << xmlEscape(sites->second.slider) << "\" cranklength=\""
            << std::setprecision(9) << act.sliderCrank.crankLength
            << "\" gear=\"" << act.gear << "\"";
        if (needsGeneralForm(act))
          xml << generalControlLaw(act);
        else {
          if (act.type == PhPhysicsActuatorType::Position && act.gain != 0.0f)
            xml << " kp=\"" << act.gain << "\"";
          else if (act.type == PhPhysicsActuatorType::Velocity &&
                   act.gain != 0.0f)
            xml << " kv=\"" << act.gain << "\"";
          if (act.type == PhPhysicsActuatorType::Position && act.damping > 0.0f)
            xml << " kv=\"" << act.damping << "\"";
        }
        if (act.ctrlMin != act.ctrlMax)
          xml << " ctrlrange=\"" << act.ctrlMin << ' ' << act.ctrlMax
              << "\" ctrllimited=\"true\"";
        xml << forceRange(act) << "/>\n";
        continue;
      }
      // Adhesion drives a body, not a coordinate: a distinct <adhesion> element
      // that sticks the body's geoms to what they touch, scaled by gain*ctrl.
      if (act.target == PhPhysicsActuatorTarget::Body) {
        auto bn = bodyNamesById.find(act.targetId);
        if (bn == bodyNamesById.end())
          continue;
        if (!wroteActuatorHeader) {
          xml << "  <actuator>\n";
          wroteActuatorHeader = true;
        }
        const auto actName = safeName("act", actIndex++);
        actuatorNamesById[act.actuatorId] = actName;
        xml << "    <adhesion name=\"" << xmlEscape(actName) << "\" body=\""
            << xmlEscape(bn->second) << "\" gain=\"" << std::setprecision(9)
            << act.gain << "\"";
        if (act.ctrlMin != act.ctrlMax)
          xml << " ctrlrange=\"" << act.ctrlMin << ' ' << act.ctrlMax << "\"";
        xml << "/>\n";
        continue;
      }
      const bool viaTendon = act.target == PhPhysicsActuatorTarget::Tendon;
      std::string targetName;
      if (act.target == PhPhysicsActuatorTarget::DeformableTwist) {
        // The hinge flexcomp gives each free edge of an open elastic rod:
        // "<name>_twist_<e>", the last edge's "<name>_twist".
        const auto name = deformableNamesById.find(act.targetId);
        const auto deformable = std::ranges::find_if(
            snapshot.deformables, [&](const auto &candidate) {
              return candidate.deformableId == act.targetId;
            });
        if (name == deformableNamesById.end() ||
            deformable == snapshot.deformables.end() ||
            deformable->dimension != 1)
          continue;
        const int edges = static_cast<int>(deformable->elements.size() / 2);
        if (act.twistEdge >= edges)
          continue;
        targetName = name->second + "_twist";
        if (act.twistEdge < edges - 1)
          targetName += '_' + std::to_string(act.twistEdge);
      } else {
        const auto &names = viaTendon ? tendonNamesById : jointNamesById;
        auto target = names.find(act.targetId);
        if (target == names.end())
          continue; // transmission not emitted (e.g. a free joint)
        targetName = target->second;
      }
      if (!wroteActuatorHeader) {
        xml << "  <actuator>\n";
        wroteActuatorHeader = true;
      }
      const auto actName = safeName("act", actIndex++);
      actuatorNamesById[act.actuatorId] = actName;
      if (act.target == PhPhysicsActuatorTarget::DeformableTwist)
        twistActuators.emplace_back(actName, targetName);
      // A plugin's control law stands in for the built-in one.
      const auto *plugin = pluginOf(act.settings);
      const bool general = !plugin && needsGeneralForm(act);
      xml << "    <"
          << (plugin    ? "plugin"
              : general ? "general"
                        : actuatorTypeName(act.type))
          << " name=\"" << xmlEscape(actName)
          << (viaTendon ? "\" tendon=\"" : "\" joint=\"")
          << xmlEscape(targetName) << "\" gear=\"" << std::setprecision(9)
          << act.gear << "\"";
      if (plugin)
        xml << " plugin=\"" << xmlEscape(plugin->plugin()) << "\" instance=\""
            << pluginNames[plugin] << "\" actdim=\"" << plugin->activations()
            << "\"";
      // A servo needs its feedback gain: <position> holds a target with kp,
      // <velocity> with kv (carried on the actuator's gain field). Without it
      // MuJoCo's default kp=1 barely holds, and a heavy arm/winch sags.
      if (general)
        xml << generalControlLaw(act);
      else if (act.type == PhPhysicsActuatorType::Position && act.gain != 0.0f)
        xml << " kp=\"" << std::setprecision(9) << act.gain << "\"";
      else if (act.type == PhPhysicsActuatorType::Velocity && act.gain != 0.0f)
        xml << " kv=\"" << std::setprecision(9) << act.gain << "\"";
      if (!general && act.type == PhPhysicsActuatorType::Position &&
          act.damping > 0.0f)
        xml << " kv=\"" << std::setprecision(9) << act.damping << "\"";
      if (act.type == PhPhysicsActuatorType::Muscle) {
        const auto &muscle = act.muscle;
        xml << " lengthrange=\"" << muscle.lengthRangeMin << ' '
            << muscle.lengthRangeMax << "\" range=\""
            << muscle.operatingRangeMin << ' ' << muscle.operatingRangeMax
            << "\" force=\"" << muscle.peakForce << "\" timeconst=\""
            << muscle.activationTimeConstant << ' '
            << muscle.deactivationTimeConstant << "\" lmin=\""
            << muscle.normalizedLengthMin << "\" lmax=\""
            << muscle.normalizedLengthMax << "\" vmax=\""
            << muscle.normalizedVelocityMax << "\" fpmax=\""
            << muscle.passiveForceMax << "\" fvmax=\"" << muscle.activeForceMax
            << "\"";
        if (muscle.smoothingWidth > 0.0f)
          xml << " tausmooth=\"" << muscle.smoothingWidth << "\"";
      }
      if (act.ctrlMin != act.ctrlMax)
        xml << " ctrlrange=\"" << act.ctrlMin << ' ' << act.ctrlMax
            << "\" ctrllimited=\"true\"";
      xml << forceRange(act) << "/>\n";
    }
    if (wroteActuatorHeader)
      xml << "  </actuator>\n";

    if (!tactileSensorNamesById.empty()) {
      xml << "  <sensor>\n";
      for (const auto &sensor : snapshot.tactileSensors) {
        auto name = tactileSensorNamesById.find(sensor.sensorId);
        auto geom = tactileGeomNamesBySensorId.find(sensor.sensorId);
        auto mesh = tactileMeshNamesBySensorId.find(sensor.sensorId);
        if (name == tactileSensorNamesById.end() ||
            geom == tactileGeomNamesBySensorId.end() ||
            mesh == tactileMeshNamesBySensorId.end())
          continue;
        xml << "    <tactile name=\"" << xmlEscape(name->second) << "\" geom=\""
            << xmlEscape(geom->second) << "\" mesh=\""
            << xmlEscape(mesh->second) << "\"/>\n";
      }
      xml << "  </sensor>\n";
    }

    xml << "</mujoco>\n";
    return xml.str();
  }

  void indexModel(const PhPhysicsSceneSnapshot &snapshot) {
    bodiesById.clear();
    deformablesById.clear();
    geomRecordsById.clear();

    for (const auto &[geomName, record] : geomRecordsByName) {
      const int geomId = mj_name2id(model, mjOBJ_GEOM, geomName.c_str());
      if (geomId >= 0)
        geomRecordsById[geomId] = record;
    }

    actuatorCtrlById.clear();
    for (const auto &[actId, actName] : actuatorNamesById) {
      const int aid = mj_name2id(model, mjOBJ_ACTUATOR, actName.c_str());
      if (aid >= 0)
        actuatorCtrlById[actId] = aid;
    }

    for (const auto &bodyDesc : snapshot.bodies) {
      auto nameIt = bodyNamesById.find(bodyDesc.bodyId);
      if (nameIt == bodyNamesById.end())
        continue;

      BodyRecord record;
      record.bodyId = bodyDesc.bodyId;
      record.nodeId = bodyDesc.nodeId;
      record.bodyName = nameIt->second;
      record.motion = bodyDesc.motion;
      record.bodyIndex = mj_name2id(model, mjOBJ_BODY, record.bodyName.c_str());
      if (record.bodyIndex < 0)
        continue;
      record.mocapId = model->body_mocapid[record.bodyIndex];

      for (int joint = 0; joint < model->njnt; ++joint) {
        if (model->jnt_bodyid[joint] == record.bodyIndex &&
            model->jnt_type[joint] == mjJNT_FREE) {
          record.qposAdr = model->jnt_qposadr[joint];
          record.qvelAdr = model->jnt_dofadr[joint];
          break;
        }
      }
      bodiesById[record.bodyId] = std::move(record);
    }
    for (const auto &deformable : snapshot.deformables) {
      auto name = deformableNamesById.find(deformable.deformableId);
      if (name == deformableNamesById.end())
        continue;
      const int flexIndex = mj_name2id(model, mjOBJ_FLEX, name->second.c_str());
      if (flexIndex >= 0)
        deformablesById[deformable.deformableId] = {
            deformable.deformableId, deformable.nodeId, flexIndex};
    }
    for (const auto &sensor : snapshot.tactileSensors) {
      auto name = tactileSensorNamesById.find(sensor.sensorId);
      if (name == tactileSensorNamesById.end())
        continue;
      const int sensorIndex =
          mj_name2id(model, mjOBJ_SENSOR, name->second.c_str());
      if (sensorIndex >= 0)
        tactileSensorsById[sensor.sensorId] = {sensor.sensorId, sensor.nodeId,
                                               sensorIndex};
    }
  }

  void applyBodyDamping(const PhPhysicsSceneSnapshot &snapshot) {
    if (!model || authoredDofDamping.size() != static_cast<size_t>(model->nv))
      return;
    std::copy(authoredDofDamping.begin(), authoredDofDamping.end(),
              model->dof_damping);
    for (const auto &body : snapshot.bodies) {
      auto recordIt = bodiesById.find(body.bodyId);
      if (recordIt == bodiesById.end() || recordIt->second.bodyIndex < 0)
        continue;
      const int bodyIndex = recordIt->second.bodyIndex;
      const int first = model->body_jntadr[bodyIndex]; // -1 when it has none
      for (int joint = first; joint < first + model->body_jntnum[bodyIndex];
           ++joint) {
        const int dof = model->jnt_dofadr[joint];
        int count = 1;
        float rate = body.angularDamping;
        switch (model->jnt_type[joint]) {
        case mjJNT_FREE:
          for (int axis = 0; axis < 3; ++axis)
            model->dof_damping[dof + axis] +=
                std::max(0.0f, body.linearDamping) * model->dof_M0[dof + axis];
          for (int axis = 3; axis < 6; ++axis)
            model->dof_damping[dof + axis] +=
                std::max(0.0f, body.angularDamping) * model->dof_M0[dof + axis];
          continue;
        case mjJNT_BALL:
          count = 3;
          break;
        case mjJNT_SLIDE:
          rate = body.linearDamping;
          break;
        case mjJNT_HINGE:
          break;
        }
        rate = std::max(0.0f, rate);
        for (int axis = 0; axis < count; ++axis)
          model->dof_damping[dof + axis] += rate * model->dof_M0[dof + axis];
      }
    }
    for (const auto &deformable : snapshot.deformables)
      applyVertexDamping(deformable);
  }

  // Of the bodies that MuJoCo made for its vertices, or for what they hang
  // between. What it is pinned to has its own.
  void applyVertexDamping(const PhPhysicsDeformableDesc &deformable) {
    const auto found = deformablesById.find(deformable.deformableId);
    if (!(deformable.vertexDamping > 0.0f) || found == deformablesById.end())
      return;
    const int flex = found->second.flexIndex;
    const bool isBetween = model->flex_interp[flex] != 0;
    const int first =
        isBetween ? model->flex_nodeadr[flex] : model->flex_vertadr[flex];
    const int count =
        isBetween ? model->flex_nodenum[flex] : model->flex_vertnum[flex];
    const int *bodies =
        (isBetween ? model->flex_nodebodyid : model->flex_vertbodyid) + first;
    std::unordered_set<int> done;
    for (const auto &[_, body] : bodiesById)
      done.insert(body.bodyIndex);
    const mjtNum rate = mjtNum(deformable.vertexDamping) *
                        mjtNum(deformable.vertices.size()) /
                        std::max(mjtNum(deformable.mass), mjtNum(1e-6));
    for (int i = 0; i < count; ++i) {
      const int body = bodies[i];
      if (body <= 0 || !done.insert(body).second)
        continue;
      for (int dof = model->body_dofadr[body];
           dof >= 0 &&
           dof < model->body_dofadr[body] + model->body_dofnum[body];
           ++dof)
        model->dof_damping[dof] += isBetween ? rate * model->dof_M0[dof]
                                             : mjtNum(deformable.vertexDamping);
    }
  }

  // Where a body that stands at `local` in the frame of the one it hangs off
  // would be if its joint stood at 0.
  static PhTransformf atZero(const PhTransformf &local,
                             const PhPhysicsJointDesc &joint) {
    PhTransformf place(local);
    place.setRotation(*joint.zero);
    place.setPosition(PhVector3f(local.position() +
                                 local.rotation() * joint.anchor -
                                 *joint.zero * joint.anchor));
    return place;
  }
  // And how far it is from there.
  bool turnFromZero(const PhPhysicsSceneSnapshot &snapshot,
                    const PhPhysicsJointDesc &joint, mjtNum *position) const {
    const auto find = [&](const std::string &id) {
      const auto found =
          std::ranges::find(snapshot.bodies, id, &PhPhysicsBodyDesc::bodyId);
      return found == snapshot.bodies.end() ? nullptr : &*found;
    };
    const PhPhysicsBodyDesc *body = find(joint.bodyId);
    const PhPhysicsBodyDesc *parent = find(joint.connectedBodyId);
    if (!body || !parent)
      return false;
    Eigen::Quaternionf turned =
        joint.zero->toEigen().conjugate() *
        parent->worldTransform.rotation().toEigen().conjugate() *
        body->worldTransform.rotation().toEigen();
    if (turned.w() < 0.0f)
      turned.coeffs() *= -1.0f;
    if (joint.type == PhPhysicsJointType::Ball) {
      const PhQuaternionf native = toMujoco(PhQuaternionf(turned));
      const float all[4] = {native.w(), native.x(), native.y(), native.z()};
      std::ranges::copy(all, position);
    } else {
      position[0] =
          2.0f * std::atan2(turned.vec().dot(joint.axis.toEigen().normalized()),
                            turned.w());
    }
    return true;
  }

  static bool canBreak(const PhPhysicsJointDesc &joint) {
    return !joint.broken &&
           (joint.breakForce > 0.0f || joint.breakTorque > 0.0f);
  }

  // What is to be measured in each step.
  void watch(const PhPhysicsSceneSnapshot &snapshot) {
    loads.clear();
    tellsHits.clear();
    if (!model)
      return;
    for (const PhPhysicsJointDesc &joint : snapshot.joints) {
      if (!canBreak(joint))
        continue;
      JointLoad load{.jointId = joint.jointId,
                     .anchor = toMujoco(joint.anchor)};
      if (const auto loop = equalityNamesById.find("joint:" + joint.jointId);
          loop != equalityNamesById.end())
        load.equality = mj_name2id(model, mjOBJ_EQUALITY, loop->second.c_str());
      else if (const auto body = bodiesById.find(joint.bodyId);
               body != bodiesById.end())
        load.body = body->second.bodyIndex;
      if (load.equality >= 0 || load.body > 0)
        loads.push_back(std::move(load));
    }
    std::unordered_set<std::string_view> telling;
    for (const PhPhysicsBodyDesc &body : snapshot.bodies)
      if (body.tellHits)
        telling.insert(body.bodyId);
    if (telling.empty())
      return;
    tellsHits.resize(static_cast<size_t>(model->ngeom));
    for (const auto &[geom, record] : geomRecordsById)
      tellsHits[static_cast<size_t>(geom)] = telling.contains(record.bodyId);
  }

  void measure() {
    if (!loads.empty())
      measureLoads();
    if (!tellsHits.empty())
      takeHits();
  }

  void measureLoads() {
    if (std::ranges::any_of(loads,
                            [](const auto &load) { return load.body > 0; }))
      mj_rnePostConstraint(model, data);
    for (JointLoad &load : loads) {
      mjtNum torque[3] = {}, force[3] = {};
      if (load.equality >= 0) {
        // Three rows of a force, and as many of a torque where it is a weld.
        int row = 0;
        for (int i = 0; i < data->nefc && row < 6; ++i)
          if (data->efc_type[i] == mjCNSTR_EQUALITY &&
              data->efc_id[i] == load.equality) {
            (row < 3 ? force[row] : torque[row - 3]) = data->efc_force[i];
            ++row;
          }
      } else {
        // As it is told, about the middle of the whole tree.
        const mjtNum *load6 = data->cfrc_int + 6 * load.body;
        const mjtNum anchor[3] = {load.anchor.x(), load.anchor.y(),
                                  load.anchor.z()};
        mjtNum at[3], arm[3], moved[3];
        mju_mulMatVec3(at, data->xmat + 9 * load.body, anchor);
        mju_addTo3(at, data->xpos + 3 * load.body);
        mju_copy3(force, load6 + 3);
        mju_sub3(arm, data->subtree_com + 3 * model->body_rootid[load.body],
                 at);
        mju_cross(moved, arm, force);
        mju_add3(torque, load6, moved);
      }
      load.force = std::max(load.force, static_cast<float>(mju_norm3(force)));
      load.torque =
          std::max(load.torque, static_cast<float>(mju_norm3(torque)));
    }
  }

  void takeHits() {
    for (int i = 0; i < data->ncon; ++i) {
      const mjContact &contact = data->contact[i];
      if (contact.geom1 < 0 || contact.geom2 < 0)
        continue;
      const bool isOne = tellsHits[static_cast<size_t>(contact.geom1)];
      const bool isTwo = tellsHits[static_cast<size_t>(contact.geom2)];
      if (!isOne && !isTwo)
        continue;
      const auto one = geomRecordsById.find(contact.geom1);
      const auto two = geomRecordsById.find(contact.geom2);
      if (one == geomRecordsById.end() || two == geomRecordsById.end())
        continue;
      mjtNum wrench[6] = {};
      mj_contactForce(model, data, i, wrench);
      const PhVector3f at = toPhantom(toMujocoVector3(contact.pos));
      const PhVector3f on = toPhantom(toMujocoVector3(contact.frame)) *
                            static_cast<float>(wrench[0] * model->opt.timestep);
      if (isOne)
        hits.add(one->second.bodyId, two->second.bodyId, at, on * -1.0f);
      if (isTwo)
        hits.add(two->second.bodyId, one->second.bodyId, at, on);
    }
  }

  // Bodies that hang off others, made to turn as they are to in the world, as
  // far as their joints let them. By body; the speeds are MuJoCo's.
  void spinJoints(const std::map<int, PhVector3f> &speeds) {
    for (const auto &[body, speed] : speeds) {
      if (model->body_jntnum[body] != 1)
        continue;
      const int joint = model->body_jntadr[body];
      const int type = model->jnt_type[joint];
      if (type != mjJNT_BALL && type != mjJNT_HINGE)
        continue;
      const int parent = model->body_parentid[body];
      PhVector3f below(0.0f, 0.0f, 0.0f);
      if (const auto told = speeds.find(parent); told != speeds.end()) {
        below = told->second;
      } else if (parent > 0) {
        mjtNum velocity[6];
        mj_objectVelocity(model, data, mjOBJ_BODY, parent, velocity, 0);
        below = toMujocoVector3(velocity);
      }
      const PhVector3f turns = speed - below;
      const mjtNum world[3] = {turns.x(), turns.y(), turns.z()};
      mjtNum *own = data->qvel + model->jnt_dofadr[joint];
      if (type == mjJNT_HINGE)
        *own = mju_dot3(world, data->xaxis + 3 * joint);
      else
        mju_mulMatTVec3(own, data->xmat + 9 * body, world);
    }
  }

  void kick(const PhPhysicsSceneSnapshot &snapshot) {
    if (!model || !data)
      return;
    for (const PhPhysicsKick &kick : snapshot.kicks)
      if (const auto body = bodiesById.find(kick.bodyId);
          body != bodiesById.end())
        setFreeJointVelocity(model, data, body->second.qposAdr,
                             body->second.qvelAdr, body->second.bodyIndex,
                             kick.linearVelocity, kick.angularVelocity);
    std::map<int, PhVector3f> speeds;
    for (const PhPhysicsKick &kick : snapshot.kicks)
      if (const auto body = bodiesById.find(kick.bodyId);
          body != bodiesById.end())
        speeds[body->second.bodyIndex] = toMujocoAxial(kick.angularVelocity);
    spinJoints(speeds);
  }

  // `goesOn`: the simulation does, from where it is, in the new model.
  void rebuildFromSnapshot(const PhPhysicsSceneSnapshot &authored,
                           bool goesOn) {
    // Every rebuild recompiles the MuJoCo model, which is slow. That is
    // expected once at startup or on a real topology edit, not every frame.
    // PH_DEBUG_BODYPOS (shared with PhSceneRuntime's per-body position log)
    // also prints a counter here, so a suspiciously fast-climbing count is the
    // first thing to check when a body that should be settling instead
    // thrashes.
    if (PhEnvironment::get("PH_DEBUG_BODYPOS")) {
      static int rebuilds = 0;
      std::fprintf(stderr,
                   "[MJREBUILD] #%d (topology changed -> model "
                   "recompiled, %s)\n",
                   ++rebuilds, goesOn ? "state kept" : "sim reset");
    }
    if (goesOn) {
      keepModel();
    } else {
      before = {};
      restById.clear();
    }
    topology = topologyOf(authored);
    shapes = shapesOf(authored);
    placesById.clear();
    for (const auto &deformable : authored.deformables)
      placesById[deformable.deformableId] = placesOf(deformable);
    structure = authored.structure;
    PhPhysicsSceneSnapshot snapshot = authored;
    std::erase_if(snapshot.joints,
                  [](const auto &joint) { return joint.broken; });
    for (auto &deformable : snapshot.deformables) {
      fitDeformable(deformable);
      // MuJoCo rests a flex as it is compiled; startDeformables moves it from
      // there to where it starts.
      if (startsDeformed(deformable))
        deformable.vertices = deformable.restVertices;
    }
    for (auto &tendon : snapshot.tendons)
      fitTendon(tendon, snapshot.actuators);
    restBodies(snapshot);
    desc = snapshot.world;
    clearModel();
    buildMaps(snapshot);
    bodyNamesById.clear();
    jointNamesById.clear();
    tendonNamesById.clear();
    actuatorNamesById.clear();
    equalityNamesById.clear();
    twistActuators.clear();
    geomRecordsByName.clear();
    geomNamesByColliderId.clear();

    const std::string xml = buildXml(snapshot);
    // PH_MUJOCO_DUMP_XML=1 prints the exact regenerated model MuJoCo compiles.
    // Reach for this whenever the imported scene behaves differently from the
    // source MJCF loaded directly: diff this against the original to catch
    // what the snapshot round-trip lost or duplicated (this is how a
    // multi-joint body being emitted three times, once per joint, was found).
    if (PhEnvironment::get("PH_MUJOCO_DUMP_XML"))
      std::fprintf(stderr, "%s\n", xml.c_str());
    // PH_MUJOCO_DUMP_XML_TO=<path> writes the same text to a file instead, so
    // two rebuilds (e.g. two play sessions of the same scene) can be diffed
    // directly against each other rather than eyeballed from a log.
    if (const auto dumpPath = PhEnvironment::get("PH_MUJOCO_DUMP_XML_TO")) {
      if (std::FILE *f = std::fopen(dumpPath->c_str(), "w")) {
        std::fwrite(xml.data(), 1, xml.size(), f);
        std::fclose(f);
      }
    }
    if (!pluginNames.empty())
      loadMujocoPlugins();
    char error[2048] = {};
    mjSpec *spec =
        mj_parseXMLString(xml.c_str(), nullptr, error, sizeof(error));
    if (!spec) {
      PH_LOG_ERROR("MuJoCo rejected the physics world: {}", error);
      return;
    }
    if (!attachMeshData(spec)) {
      mj_deleteSpec(spec);
      return;
    }
    // A rod gets its twist hinges from flexcomp while the XML is read, and only
    // where it can twist: an elastic open chain, on edges its pins leave free.
    // An actuator on an edge without one would refuse the whole world, so it
    // goes instead.
    for (const auto &[actuator, joint] : twistActuators) {
      if (mjs_findElement(spec, mjOBJ_JOINT, joint.c_str()))
        continue;
      if (mjsElement *element =
              mjs_findElement(spec, mjOBJ_ACTUATOR, actuator.c_str()))
        mjs_delete(spec, element);
      PH_LOG_WARN("MuJoCo world: actuator '{}' drops: the rod has no twist "
                  "joint '{}' (it needs elasticity, an open chain and an "
                  "unpinned edge)",
                  actuator, joint);
    }

    // A world MuJoCo refuses simulates nothing, and nothing else says why.
    model = mj_compile(spec, nullptr);
    // A plugin generates its mesh in its own frame and the compiler re-centres
    // it, taking the geom along. Compile again with each geom stated so that
    // it lands where its collider is.
    if (model && !sdfGeoms.empty()) {
      for (const auto &[name, local] : sdfGeoms) {
        const int geom = mj_name2id(model, mjOBJ_GEOM, name.c_str());
        mjsGeom *authored =
            mjs_asGeom(mjs_findElement(spec, mjOBJ_GEOM, name.c_str()));
        if (geom < 0 || !authored || model->geom_dataid[geom] < 0)
          continue;
        const int mesh = model->geom_dataid[geom];
        const PhVector3f position = toMujoco(local.position());
        const PhQuaternionf rotation = toMujoco(local.rotation());
        const mjtNum compiled[4] = {rotation.w(), rotation.x(), rotation.y(),
                                    rotation.z()};
        mjtNum inverse[4], offset[3];
        mju_negQuat(inverse, model->mesh_quat + 4 * mesh);
        mju_mulQuat(authored->quat, compiled, inverse);
        mju_rotVecQuat(offset, model->mesh_pos + 3 * mesh, authored->quat);
        for (int axis = 0; axis < 3; ++axis)
          authored->pos[axis] = position[axis] - offset[axis];
      }
      mj_deleteModel(model);
      model = mj_compile(spec, nullptr);
    }
    if (!model)
      PH_LOG_ERROR("MuJoCo could not compile the physics world: {}",
                   mjs_getError(spec));
    mj_deleteSpec(spec);
    if (!model)
      return;
    writeGrounds();

    const PhVector3f gravity = toMujoco(desc.gravity);
    model->opt.gravity[0] = gravity.x();
    model->opt.gravity[1] = gravity.y();
    model->opt.gravity[2] = gravity.z();
    applySettings(*model, snapshot);
    authoredDofDamping.assign(model->dof_damping,
                              model->dof_damping + model->nv);
    data = mj_makeData(model);
    if (!data) {
      mj_deleteModel(model);
      model = nullptr;
      return;
    }
    // The pool is owned by mjData and released by mj_deleteData.
    const int workerThreads = threadCount(desc, *model);
    if (workerThreads > 1)
      mju_threadpool(data, workerThreads);

    indexModel(snapshot);
    applyBodyDamping(snapshot);

    // Start the joints where the scene says they start, then settle the derived
    // state so the first frame is the intended pose rather than zero.
    bool posed = false;
    for (const auto &joint : snapshot.joints) {
      auto jn = jointNamesById.find(joint.jointId);
      const bool isTurned =
          joint.zero && (joint.type == PhPhysicsJointType::Hinge ||
                         joint.type == PhPhysicsJointType::Ball);
      if (jn == jointNamesById.end() ||
          (joint.initialPosition == 0.0f && !isTurned))
        continue;
      const int id = mj_name2id(model, mjOBJ_JOINT, jn->second.c_str());
      if (id < 0)
        continue;
      const int qpos = model->jnt_qposadr[id];
      if (isTurned) {
        posed |= turnFromZero(authored, joint, data->qpos + qpos);
      } else if (qpos >= 0 && qpos < model->nq) {
        data->qpos[qpos] = joint.initialPosition;
        posed = true;
      }
    }
    watch(authored);
    // Where the vertices are, startDeformables goes by.
    if (posed || std::ranges::any_of(authored.deformables, startsDeformed))
      mj_forward(model, data);
    startDeformables(authored, snapshot);
    takeOver(authored);
    for (const auto &body : authored.bodies) {
      auto recordIt = bodiesById.find(body.bodyId);
      if (recordIt == bodiesById.end())
        continue;
      if (body.motion == PhPhysicsBodyMotion::Kinematic) {
        setMocapState(model, data, recordIt->second.mocapId,
                      body.worldTransform);
      } else if (!startsAsleep(body) && !takeOverFree(body)) {
        // A body that starts asleep is left exactly as compiled. It is already
        // where the scene put it, and MuJoCo takes any write to a sleeping
        // tree's position -- one float's rounding is enough -- for something
        // having moved it, and wakes it.
        setFreeJointState(model, data, recordIt->second.qposAdr,
                          recordIt->second.qvelAdr, recordIt->second.bodyIndex,
                          body.worldTransform, body.linearVelocity,
                          body.angularVelocity);
      }
    }
    takeOverEqualities();
    startSpinning(snapshot);
    before = {};
    applyControls(snapshot);
    takePulls(snapshot);
    mj_forward(model, data);
  }

  // Those whose joints are new start as fast as the scene says.
  void startSpinning(const PhPhysicsSceneSnapshot &snapshot) {
    std::map<int, PhVector3f> speeds;
    for (const PhPhysicsBodyDesc &body : snapshot.bodies)
      if (const auto record = bodiesById.find(body.bodyId);
          record != bodiesById.end() &&
          body.motion == PhPhysicsBodyMotion::Dynamic &&
          !goingOn.contains(body.bodyId))
        speeds[record->second.bodyIndex] = toMujocoAxial(body.angularVelocity);
    if (std::ranges::all_of(speeds, [](const auto &each) {
          return each.second.squaredNorm() == 0.0f;
        }))
      return;
    mj_kinematics(model, data);
    mj_comPos(model, data);
    mj_comVel(model, data);
    spinJoints(speeds);
  }

  // Where a body is in the model as it is compiled.
  struct Rest {
    std::string parent;
    std::vector<std::string> joints;
    std::optional<PhQuaternionf> zero; // of its joint, when it is one
    PhTransformf local;                // as seen from `parent`, or in the world
  };

  // Whether a deformable goes on from where it is.
  bool isOld(const std::string &deformableId) const {
    const auto was = before.places.find(deformableId);
    const auto is = placesById.find(deformableId);
    return was != before.places.end() && is != placesById.end() &&
           was->second == is->second;
  }

  // A joint counts from where its bodies are as the model is compiled. The
  // scene tells where they have got to since: those whose joints go on are put
  // back to where these had their zero, and takeOver() turns them from there.
  void restBodies(PhPhysicsSceneSnapshot &snapshot) {
    std::unordered_map<std::string, const PhPhysicsBodyDesc *> bodyById;
    std::unordered_map<std::string, Rest> rests;
    for (const auto &body : snapshot.bodies) {
      bodyById[body.bodyId] = &body;
      rests[body.bodyId].local = body.worldTransform;
    }
    std::unordered_map<std::string, const PhPhysicsJointDesc *> first;
    // As buildXml() hangs them one off the other.
    for (const auto &joint : snapshot.joints) {
      const auto body = bodyById.find(joint.bodyId);
      if (body == bodyById.end() ||
          body->second->motion == PhPhysicsBodyMotion::Kinematic)
        continue;
      Rest &rest = rests[joint.bodyId];
      if (!rest.joints.empty() && rest.parent != joint.connectedBodyId)
        continue;
      rest.parent = joint.connectedBodyId;
      rest.joints.push_back(joint.jointId);
      rest.zero = rest.joints.size() == 1 ? joint.zero : std::nullopt;
      first[joint.bodyId] = rest.zero ? &joint : nullptr;
    }
    // So are bodies with vertices on them, which are as far from the others as
    // they were, and those a spool winds up. What is pinned only now is where
    // the scene says.
    std::unordered_set<std::string> held;
    const auto eachPinned = [&](bool old, const auto &take) {
      for (const auto &deformable : snapshot.deformables)
        if (isOld(deformable.deformableId) == old) {
          for (const auto &pin : deformable.pins)
            take(pin.bodyId);
          for (const auto &pin : deformable.controlPins)
            take(pin.bodyId);
        }
    };
    eachPinned(true, [&](const std::string &id) { held.insert(id); });
    for (const auto &tendon : snapshot.tendons)
      if (before.tendons.contains(tendon.tendonId) &&
          std::ranges::any_of(tendon.attachments, [](const auto &attachment) {
            return attachment.type == PhPhysicsTendonAttachmentType::Spool;
          }))
        for (const auto &attachment : tendon.attachments)
          held.insert(attachment.bodyId);
    eachPinned(false, [&](const std::string &id) { held.erase(id); });

    goingOn.clear();
    std::unordered_map<std::string, PhTransformf> places;
    const std::function<const PhTransformf &(const PhPhysicsBodyDesc &)>
        placeOf = [&](const PhPhysicsBodyDesc &body) -> const PhTransformf & {
      if (const auto known = places.find(body.bodyId); known != places.end())
        return known->second;
      PhTransformf &place = places[body.bodyId] = body.worldTransform;
      Rest &rest = rests[body.bodyId];
      const auto was = restById.find(body.bodyId);
      const bool isSame =
          before.bodies.contains(body.bodyId) && was != restById.end() &&
          was->second.parent == rest.parent &&
          was->second.joints == rest.joints && was->second.zero == rest.zero;
      const auto parent =
          rest.joints.empty() ? bodyById.end() : bodyById.find(rest.parent);
      if (isSame && !rest.joints.empty())
        goingOn.insert(body.bodyId);
      if (parent != bodyById.end()) {
        const PhTransformf above = placeOf(*parent->second);
        const PhTransformf &told = parent->second->worldTransform;
        rest.local =
            isSame ? was->second.local : within(told, body.worldTransform);
        const PhPhysicsJointDesc *joint = first[body.bodyId];
        if (!isSame && joint)
          rest.local = atZero(rest.local, *joint);
        if (isSame || joint || !(above == told))
          place = outOf(above, rest.local);
      } else if (isSame && (!rest.joints.empty() ||
                            (held.contains(body.bodyId) &&
                             body.motion != PhPhysicsBodyMotion::Static))) {
        place = rest.local = was->second.local;
      }
      return place;
    };
    for (const auto &body : snapshot.bodies)
      placeOf(body);
    // What is new inside one of them goes back with it.
    for (auto &deformable : snapshot.deformables) {
      if (isOld(deformable.deformableId) || needsVertexBodies(deformable) ||
          !deformable.fixedVertices.empty())
        continue;
      std::set<std::string> hosts;
      for (const auto &pin : deformable.pins)
        hosts.insert(pin.bodyId);
      for (const auto &pin : deformable.controlPins)
        hosts.insert(pin.bodyId);
      const auto host =
          hosts.size() == 1 ? bodyById.find(*hosts.begin()) : bodyById.end();
      if (host == bodyById.end())
        continue;
      const PhTransformf &told = host->second->worldTransform;
      if (const PhTransformf &place = places[*hosts.begin()]; !(place == told))
        deformable.worldTransform =
            outOf(place, within(told, deformable.worldTransform));
    }
    for (auto &body : snapshot.bodies)
      body.worldTransform = places[body.bodyId];
    restById = std::move(rests);
  }

  // Everything but the bodies that are free goes on from where it was.
  void takeOver(const PhPhysicsSceneSnapshot &authored) {
    if (!before)
      return;
    const mjModel *from = before.model.get();
    const mjData *was = before.data.get();
    data->time = was->time;
    for (const auto &joint : authored.joints)
      if (goingOn.contains(joint.bodyId))
        copyJoint(
            from, was, before.find(mjOBJ_JOINT, before.joints, joint.jointId),
            model, data,
            Before::find(model, mjOBJ_JOINT, jointNamesById, joint.jointId));
    // A deformable's own bodies are named after it: "flex_2_17".
    std::unordered_map<std::string, std::string> oldNames;
    for (const auto &[id, name] : deformableNamesById)
      if (const auto old = before.deformables.find(id);
          old != before.deformables.end() && isOld(id))
        oldNames[name] = old->second;
    for (int body = 1; !oldNames.empty() && body < model->nbody; ++body) {
      const std::string name = mj_id2name(model, mjOBJ_BODY, body)
                                   ? mj_id2name(model, mjOBJ_BODY, body)
                                   : "";
      const size_t end = name.find('_', name.find('_') + 1);
      const auto old = oldNames.find(name.substr(0, end));
      if (end == std::string::npos || old == oldNames.end())
        continue;
      const int same = mj_name2id(from, mjOBJ_BODY,
                                  (old->second + name.substr(end)).c_str());
      if (same < 0 || from->body_jntnum[same] != model->body_jntnum[body])
        continue;
      for (int joint = 0; joint < model->body_jntnum[body]; ++joint)
        copyJoint(from, was, from->body_jntadr[same] + joint, model, data,
                  model->body_jntadr[body] + joint);
    }
    takeOverPlastic();
    for (const auto &[id, name] : actuatorNamesById) {
      const int old = before.find(mjOBJ_ACTUATOR, before.actuators, id);
      const int now = mj_name2id(model, mjOBJ_ACTUATOR, name.c_str());
      if (old >= 0 && now >= 0 && model->actuator_actadr[now] >= 0 &&
          from->actuator_actadr[old] >= 0 &&
          from->actuator_actnum[old] == model->actuator_actnum[now])
        mju_copy(data->act + model->actuator_actadr[now],
                 was->act + from->actuator_actadr[old],
                 model->actuator_actnum[now]);
    }
    for (const auto &[plugin, name] : pluginNames) {
      const auto known = before.plugins.find(plugin);
      if (known == before.plugins.end())
        continue;
      const int old = mj_name2id(from, mjOBJ_PLUGIN, known->second.c_str());
      const int now = mj_name2id(model, mjOBJ_PLUGIN, name.c_str());
      if (old >= 0 && now >= 0 &&
          from->plugin_statenum[old] == model->plugin_statenum[now])
        mju_copy(data->plugin_state + model->plugin_stateadr[now],
                 was->plugin_state + from->plugin_stateadr[old],
                 model->plugin_statenum[now]);
    }
  }

  // What tendons and deformables that gave way have come to.
  void takeOverPlastic() {
    const mjModel *from = before.model.get();
    if (!from->nplastic || !model->nplastic)
      return;
    // MuJoCo says only where each begins.
    const auto lengthAt = [](const mjModel *in, int address) {
      int end = static_cast<int>(in->nplastic);
      const auto take = [&](const int *addresses, int count) {
        for (int i = 0; i < count; ++i)
          if (addresses[i] > address)
            end = std::min(end, addresses[i]);
      };
      take(in->jnt_plasticadr, static_cast<int>(in->njnt));
      take(in->tendon_plasticadr, static_cast<int>(in->ntendon));
      take(in->flex_plasticadr, static_cast<int>(in->nflex));
      return end - address;
    };
    const auto copy = [&](int old, int now) {
      if (old < 0 || now < 0)
        return;
      if (const int length = lengthAt(model, now);
          length == lengthAt(from, old))
        mju_copy(data->plastic + now, before.data->plastic + old, length);
    };
    for (const auto &[id, name] : tendonNamesById) {
      const int old = before.find(mjOBJ_TENDON, before.tendons, id);
      const int now = mj_name2id(model, mjOBJ_TENDON, name.c_str());
      if (old >= 0 && now >= 0)
        copy(from->tendon_plasticadr[old], model->tendon_plasticadr[now]);
    }
    for (const auto &[id, name] : deformableNamesById) {
      const int old = before.find(mjOBJ_FLEX, before.deformables, id);
      const int now = mj_name2id(model, mjOBJ_FLEX, name.c_str());
      if (old >= 0 && now >= 0 && isOld(id))
        copy(from->flex_plasticadr[old], model->flex_plasticadr[now]);
    }
  }

  // A body that flies goes on as it did, unless the scene has put it elsewhere
  // or given it another speed. What the scene knows of it is rounded, and its
  // velocity from before the last step.
  bool takeOverFree(const PhPhysicsBodyDesc &body) {
    const auto was = before.bodies.find(body.bodyId);
    const auto is = bodiesById.find(body.bodyId);
    if (was == before.bodies.end() || is == bodiesById.end() ||
        was->second.qposAdr < 0 || is->second.qposAdr < 0 ||
        !was->second.isSaid)
      return false;
    const PhTransformf &said = was->second.saidPose;
    const PhTransformf &told = body.worldTransform;
    const float far = said.position().norm();
    if ((told.position() - said.position()).norm() > 1e-4f + 1e-5f * far ||
        std::abs(told.rotation().dot(said.rotation())) < 1.0f - 1e-6f ||
        !(body.linearVelocity == was->second.saidVelocity) ||
        !(body.angularVelocity == was->second.saidTurning))
      return false;
    return copyJoint(before.model.get(), before.data.get(),
                     before.model->body_jntadr[was->second.bodyIndex], model,
                     data, model->body_jntadr[is->second.bodyIndex]);
  }

  // Two bodies held together are so the way they were as that began: MuJoCo
  // takes it from where they are in the model.
  void takeOverEqualities() {
    if (!before)
      return;
    bool isPlaced = false;
    for (const auto &[id, name] : equalityNamesById) {
      const int now = mj_name2id(model, mjOBJ_EQUALITY, name.c_str());
      if (now < 0)
        continue;
      mjtNum *held = model->eq_data + mjNEQDATA * now;
      const int old = before.find(mjOBJ_EQUALITY, before.equalities, id);
      const mjtNum *was =
          old < 0 ? nullptr : before.model->eq_data + mjNEQDATA * old;
      if (was && before.model->eq_type[old] == model->eq_type[now] &&
          mju_dist3(was, held) < 1e-9) {
        mju_copy(held, was, mjNEQDATA);
        continue;
      }
      if (!id.starts_with("joint:"))
        continue; // vertices, which are where they are in the model
      if (!std::exchange(isPlaced, true))
        mj_kinematics(model, data);
      const bool isWeld = model->eq_type[now] == mjEQ_WELD;
      // The anchor is in the first one for a point, in the second for a weld.
      int in = model->eq_obj1id[now], other = model->eq_obj2id[now];
      if (isWeld)
        std::swap(in, other);
      mjtNum anchor[3];
      mju_mulMatVec3(anchor, data->xmat + 9 * in, held);
      mju_addTo3(anchor, data->xpos + 3 * in);
      mju_subFrom3(anchor, data->xpos + 3 * other);
      mju_mulMatTVec3(held + 3, data->xmat + 9 * other, anchor);
      if (isWeld) {
        mjtNum back[4];
        mju_negQuat(back, data->xquat + 4 * other);
        mju_mulQuat(held + 6, back, data->xquat + 4 * in);
      }
    }
  }

  // Moves the free vertices of the deformables that start out deformed from
  // where they were compiled, at rest, along the slides of their own bodies.
  void startDeformables(const PhPhysicsSceneSnapshot &authored,
                        const PhPhysicsSceneSnapshot &compiled) {
    for (size_t at = 0; at < authored.deformables.size(); ++at) {
      const auto &deformable = authored.deformables[at];
      const auto record = deformablesById.find(deformable.deformableId);
      if (!startsDeformed(deformable) || record == deformablesById.end() ||
          isOld(deformable.deformableId))
        continue;
      const PhMatrix4f toWorld =
          compiled.deformables[at].worldTransform.toMatrix();
      const int address = model->flex_vertadr[record->second.flexIndex];
      for (size_t i = 0; i < deformable.vertices.size(); ++i) {
        const int vertex = address + static_cast<int>(i);
        const int body = model->flex_vertbodyid[vertex];
        if (model->body_jntnum[body] != 3)
          continue;
        const auto &local = deformable.vertices[i];
        const PhVector4f world(
            toWorld * PhVector4f(local.x(), local.y(), local.z(), 1.0f));
        const PhVector3f start = toMujoco({world.x(), world.y(), world.z()});
        const mjtNum target[3] = {start.x(), start.y(), start.z()};
        mjtNum offset[3];
        mju_sub3(offset, target, data->flexvert_xpos + 3 * vertex);
        for (int axis = 0; axis < 3; ++axis) {
          const int joint = model->body_jntadr[body] + axis;
          if (model->jnt_type[joint] == mjJNT_SLIDE)
            data->qpos[model->jnt_qposadr[joint]] +=
                mju_dot3(offset, data->xaxis + 3 * joint);
        }
      }
    }
  }

  // Whether nothing else in the model goes by what this body is like.
  bool isAlone(int body) const {
    const int tree = model->body_treeid[body];
    if (tree >= 0 &&
        (model->tree_bodynum[tree] != 1 || model->body_jntnum[body] != 1 ||
         model->jnt_type[model->body_jntadr[body]] != mjJNT_FREE))
      return false;
    for (int i = 0; i < model->nbody; ++i)
      if (i != body && model->body_parentid[i] == body)
        return false;
    for (int i = 0; i < model->nwrap; ++i) {
      const int id = model->wrap_objid[i];
      const int type = model->wrap_type[i];
      if (type == mjWRAP_SITE
              ? model->site_bodyid[id] == body
              : (type == mjWRAP_SPHERE || type == mjWRAP_CYLINDER ||
                 type == mjWRAP_SPOOL) &&
                    model->geom_bodyid[id] == body)
        return false;
    }
    for (int i = 0; i < model->nsite; ++i)
      if (model->site_bodyid[i] == body)
        return false;
    for (int i = 0; i < model->neq; ++i)
      if (model->eq_objtype[i] == mjOBJ_BODY &&
          (model->eq_obj1id[i] == body || model->eq_obj2id[i] == body))
        return false;
    for (int i = 0; i < model->nactuator; ++i)
      if (model->actuator_trntype[i] == mjTRN_BODY &&
          model->actuator_trnid[2 * i] == body)
        return false;
    const auto isIn = [&](const int *bodies, mjtSize count) {
      return std::find(bodies, bodies + count, body) != bodies + count;
    };
    return !isIn(model->flex_vertbodyid, model->nflexvert) &&
           !isIn(model->flex_nodebodyid, model->nflexnode);
  }

  // How far from where a body is its geoms reach.
  mjtNum reachOf(int body) const {
    mjtNum reach = 0.0;
    const int first = model->body_geomadr[body];
    for (int geom = first; geom < first + model->body_geomnum[body]; ++geom)
      reach = std::max(reach, model->geom_type[geom] == mjGEOM_PLANE
                                  ? mjMAXVAL
                                  : mju_norm3(model->geom_pos + 3 * geom) +
                                        model->geom_rbound[geom]);
    return reach;
  }

  // What sleeps does not see that what it lies on is no longer there, nor does
  // something that never moves wake it by growing into it.
  void wakeNear(int body, mjtNum reach) {
    if (!(model->opt.enableflags & mjENBL_SLEEP))
      return;
    for (int geom = 0; geom < model->ngeom; ++geom) {
      const int tree = model->body_treeid[model->geom_bodyid[geom]];
      if (tree >= 0 && data->tree_asleep[tree] >= 0 &&
          mju_dist3(data->geom_xpos + 3 * geom, data->xpos + 3 * body) <
              reach + model->geom_rbound[geom] + 0.01)
        data->qvel[model->tree_dofadr[tree]] = 1e-9;
    }
  }

  // Has a body another shape, in the model there is. MuJoCo says of the body by
  // itself what it makes of that; `isWhole` where that is not enough.
  bool changeShape(const PhPhysicsBodyDesc &body, bool &isWhole) {
    const auto &colliders = collidersByBodyId[body.bodyId];
    // A mesh has more or less of everything when its proportions are others.
    for (const auto &collider : colliders) {
      const auto shape = shapesById.find(collider.shapeId);
      if (shape == shapesById.end() || pluginOf(collider.settings) ||
          usesMeshGeometry(shape->second.type) ||
          shape->second.type == PhCollisionShapeType::HeightField)
        return false;
    }
    const auto name = bodyNamesById.find(body.bodyId);
    const int id = name == bodyNamesById.end()
                       ? -1
                       : mj_name2id(model, mjOBJ_BODY, name->second.c_str());
    if (id < 0)
      return false;
    std::ostringstream xml;
    xml << "<mujoco><compiler angle=\"radian\" autolimits=\"true\"/>"
           "<worldbody><body name=\"body\">\n";
    if (body.motion == PhPhysicsBodyMotion::Dynamic)
      xml << "<freejoint/>\n";
    emitInertia(xml, body, "");
    const auto records = std::exchange(geomRecordsByName, {});
    const auto names = std::exchange(geomNamesByColliderId, {});
    int geomIndex = 0;
    const bool hasGeom = emitGeoms(xml, body, "", geomIndex);
    const auto inSmall = std::exchange(geomNamesByColliderId, names);
    geomRecordsByName = records;
    xml << "</body></worldbody></mujoco>\n";
    if (!hasGeom)
      return false;
    mjSpec *spec = mj_parseXMLString(xml.str().c_str(), nullptr, nullptr, 0);
    const std::unique_ptr<mjModel, void (*)(mjModel *)> small(
        spec ? mj_compile(spec, nullptr) : nullptr, mj_deleteModel);
    if (spec)
      mj_deleteSpec(spec);
    // MuJoCo leaves out what is nought for a body it compiled as simple, and
    // ends the process when it no longer is.
    if (!small || (model->body_simple[id] &&
                   small->body_sameframe[1] != mjSAMEFRAME_BODY))
      return false;

    const mjtNum reached = reachOf(id);
    std::vector<std::pair<int, int>> geoms; // there, and here
    for (const auto &[colliderId, geomName] : inSmall) {
      const auto here = names.find(colliderId);
      const int geom = here == names.end() ? -1
                                           : mj_name2id(model, mjOBJ_GEOM,
                                                        here->second.c_str());
      if (geom < 0)
        return false;
      geoms.emplace_back(mj_name2id(small.get(), mjOBJ_GEOM, geomName.c_str()),
                         geom);
    }
    for (const auto &[from, to] : geoms) {
      mju_copy3(model->geom_size + 3 * to, small->geom_size + 3 * from);
      mju_copy3(model->geom_pos + 3 * to, small->geom_pos + 3 * from);
      mju_copy4(model->geom_quat + 4 * to, small->geom_quat + 4 * from);
      mju_copy(model->geom_aabb + 6 * to, small->geom_aabb + 6 * from, 6);
      model->geom_rbound[to] = small->geom_rbound[from];
      mju_copy(model->geom_fluid + mjNFLUID * to,
               small->geom_fluid + mjNFLUID * from, mjNFLUID);
      model->geom_sameframe[to] = small->geom_sameframe[from];
    }
    mju_copy3(model->body_ipos + 3 * id, small->body_ipos + 3);
    mju_copy4(model->body_iquat + 4 * id, small->body_iquat + 4);
    mju_copy3(model->body_inertia + 3 * id, small->body_inertia + 3);
    model->body_sameframe[id] = small->body_sameframe[1];
    const mjtNum uplift = upliftOf(body);
    const bool hadUplift =
        std::exchange(model->body_gravcomp[id], uplift) > 0.0;
    wakeNear(id, std::max(reached, reachOf(id)));

    if (hadUplift != (uplift > 0.0) || !isAlone(id) ||
        model->body_geomnum[id] != small->body_geomnum[1] ||
        model->body_bvhnum[id] != small->body_bvhnum[1]) {
      isWhole = true;
      return true;
    }
    if (const int count = small->body_bvhnum[1])
      mju_copy(model->bvh_aabb + 6 * model->body_bvhadr[id],
               small->bvh_aabb + 6 * small->body_bvhadr[1], 6 * count);
    mju_copy(model->body_invweight0 + 2 * id, small->body_invweight0 + 2, 2);
    if (const int dof = model->body_dofadr[id]; dof >= 0) {
      mju_copy(model->dof_M0 + dof, small->dof_M0, 6);
      mju_copy(model->dof_invweight0 + dof, small->dof_invweight0, 6);
    }
    return true;
  }

  // Changes what collides of the bodies whose shapes are others now, and
  // nothing of the rest. Not where the model would need more than other numbers
  // for it: then it is to be built anew.
  bool changeShapes(const PhPhysicsSceneSnapshot &snapshot) {
    const auto oldShapes = std::exchange(shapesById, {});
    const auto oldColliders = std::exchange(collidersByBodyId, {});
    buildMaps(snapshot);
    if (!model || !data)
      return false;
    const auto isSame = [&](const PhPhysicsColliderDesc &a,
                            const PhPhysicsColliderDesc &b) {
      const auto was = oldShapes.find(a.shapeId);
      const auto is = shapesById.find(b.shapeId);
      if (was == oldShapes.end() || is == shapesById.end())
        return was == oldShapes.end() && is == shapesById.end();
      return isSameShape(was->second, is->second) &&
             a.localTransform.position() == b.localTransform.position() &&
             a.localTransform.rotation() == b.localTransform.rotation();
    };
    bool isWhole = false;
    for (const auto &body : snapshot.bodies) {
      const auto was = oldColliders.find(body.bodyId);
      const auto is = collidersByBodyId.find(body.bodyId);
      if (was == oldColliders.end() || is == collidersByBodyId.end() ||
          std::ranges::equal(was->second, is->second, isSame))
        continue;
      // What has another kind of shape is another geom.
      if (!std::ranges::equal(was->second, is->second,
                              [&](const auto &a, const auto &b) {
                                const auto old = oldShapes.find(a.shapeId);
                                const auto now = shapesById.find(b.shapeId);
                                return old != oldShapes.end() &&
                                       now != shapesById.end() &&
                                       old->second.type == now->second.type;
                              }) ||
          !changeShape(body, isWhole))
        return false;
    }
    if (isWhole) {
      if (!scratch)
        scratch.reset(mj_makeData(model));
      if (!scratch)
        return false;
      // It takes from where the bodies are in the model how they are held
      // together, which may be otherwise by now: see takeOverEqualities().
      const std::vector<mjtNum> held(model->eq_data,
                                     model->eq_data + mjNEQDATA * model->neq);
      mj_setConst(model, scratch.get());
      std::ranges::copy(held, model->eq_data);
    }
    shapes = shapesOf(snapshot);
    // A ray may come before the next step.
    mj_kinematics(model, data);
    return true;
  }

  // Whether the world was last built from this topology -- even if MuJoCo
  // refused it: the same scene would be refused again, and compiling it every
  // frame only ties up a core and floods the log. It is tried again when the
  // scene changes.
  bool topologyMatches(const PhPhysicsSceneSnapshot &snapshot) const {
    return topology == topologyOf(snapshot);
  }

  // Of one that can break: the most it had to take since that was last told.
  struct JointLoad {
    std::string jointId;
    PhVector3f anchor;
    int body = -1;     // in the tree, or
    int equality = -1; // closing a loop
    float force = 0.0f;
    float torque = 0.0f;
  };
  std::vector<JointLoad> loads;
  std::vector<char> tellsHits; // by geom; empty when none does
  PhPhysicsHits hits;

  void collectContacts() {
    contactEvents.clear();
    if (!model || !data)
      return;

    for (int i = 0; i < data->ncon; ++i) {
      const mjContact &contact = data->contact[i];
      auto aIt = geomRecordsById.find(contact.geom1);
      auto bIt = geomRecordsById.find(contact.geom2);
      if (aIt == geomRecordsById.end() || bIt == geomRecordsById.end())
        continue;

      PhPhysicsContactEvent event;
      event.bodyA = aIt->second.bodyId;
      event.bodyB = bIt->second.bodyId;
      event.colliderA = aIt->second.colliderId;
      event.colliderB = bIt->second.colliderId;
      event.point = toPhantom(toMujocoVector3(contact.pos));
      event.normal = toPhantom(toMujocoVector3(contact.frame));
      event.penetration = static_cast<float>(std::max(0.0, -contact.dist));
      mjtNum wrench[6] = {};
      mj_contactForce(model, data, i, wrench);
      event.impulse =
          static_cast<float>(std::abs(wrench[0]) * model->opt.timestep);
      contactEvents.push_back(std::move(event));
    }
  }

  PhPhysicsWorldDesc desc;
  mjModel *model = nullptr;
  mjData *data = nullptr;
  std::unordered_map<std::string, PhCollisionShapeDesc> shapesById;
  std::unordered_map<std::string, std::string> meshNamesByShapeId;
  // A collision mesh's numbers, in MuJoCo's frame, handed to the spec by
  // name once the model's XML is parsed (see attachMeshData).
  struct MeshData {
    std::vector<float> vertices;
    std::vector<int> faces;
  };
  std::unordered_map<std::string, MeshData> meshDataByName;

  static bool dumpingXml() {
    return PhEnvironment::get("PH_MUJOCO_DUMP_XML") ||
           PhEnvironment::get("PH_MUJOCO_DUMP_XML_TO");
  }

  std::unordered_map<std::string, std::string> groundNamesByShapeId;

  // From the lowest it can be to the highest; MuJoCo refuses none at all.
  static float groundRise(const PhHeightField &ground) {
    return std::max(ground.range.y() - ground.range.x(), 1e-4f);
  }

  // MuJoCo has heights as parts of that. It would stretch what it is given
  // from the lowest there is to the highest, so they are written here.
  void writeGrounds() {
    for (const auto &[shapeId, name] : groundNamesByShapeId) {
      const auto shape = shapesById.find(shapeId);
      const int id = mj_name2id(model, mjOBJ_HFIELD, name.c_str());
      if (id < 0 || shape == shapesById.end() || !shape->second.heights)
        continue;
      const PhHeightField &ground = *shape->second.heights;
      if (static_cast<uint32_t>(model->hfield_ncol[id]) != ground.columns ||
          static_cast<uint32_t>(model->hfield_nrow[id]) != ground.rows)
        continue;
      const float rise = groundRise(ground);
      std::ranges::transform(
          ground.values, model->hfield_data + model->hfield_adr[id],
          [&](float value) {
            return std::clamp((value - ground.range.x()) / rise, 0.0f, 1.0f);
          });
    }
  }

  // Whether any ground is another than the one that is met now.
  bool hasOtherGround(const PhPhysicsSceneSnapshot &snapshot) const {
    return std::ranges::any_of(snapshot.shapes, [&](const auto &shape) {
      const auto held = shapesById.find(shape.shapeId);
      return held != shapesById.end() && held->second.heights != shape.heights;
    });
  }

  // A deformable's vertices are bodies that slide, but for those that are part
  // of another body; or it has nodes that are, and the vertices are between.
  std::vector<DeformableRecord::Part>
  partsOf(const PhPhysicsDeformableDesc &deformable, int flex) const {
    using Part = DeformableRecord::Part;
    std::vector<Part> parts;
    const auto isItsOwn = [&](int body) {
      const int first = model->body_jntadr[body];
      const int count = model->body_jntnum[body];
      for (int joint = first; joint < first + count; ++joint)
        if (model->jnt_type[joint] != mjJNT_SLIDE)
          return false;
      return count > 0 && model->body_geomnum[body] == 0;
    };
    const int firstVertex = model->flex_vertadr[flex];
    const auto count = std::min(deformable.vertices.size(),
                                static_cast<size_t>(model->flex_vertnum[flex]));
    if (model->flex_interp[flex] == 0) {
      for (uint32_t i = 0; i < count; ++i)
        if (const int body =
                model->flex_vertbodyid[firstVertex + static_cast<int>(i)];
            isItsOwn(body))
          parts.push_back({body, {i}});
      return parts;
    }
    // Where they are has not been worked out yet in a model just made.
    mj_kinematics(model, data);
    mj_comPos(model, data);
    mj_flex(model, data);
    const int firstNode = model->flex_nodeadr[flex];
    const int nodes = model->flex_nodenum[flex];
    std::vector<std::array<mjtNum, 3>> places(static_cast<size_t>(nodes));
    for (int i = 0; i < nodes; ++i) {
      const int body = model->flex_nodebodyid[firstNode + i];
      parts.push_back({body, {}});
      mjtNum *const place = places[static_cast<size_t>(i)].data();
      mju_mulMatVec3(place, data->xmat + 9 * body,
                     model->flex_node + 3 * (firstNode + i));
      mju_addTo3(place, data->xpos + 3 * body);
    }
    // Each vertex goes by the node nearest to it.
    for (uint32_t i = 0; i < count; ++i) {
      const mjtNum *const at =
          data->flexvert_xpos + 3 * (firstVertex + static_cast<int>(i));
      const auto nearest =
          std::ranges::min_element(places, {}, [&](const auto &place) {
            return mju_dist3(place.data(), at);
          });
      parts[static_cast<size_t>(nearest - places.begin())].vertices.push_back(
          i);
    }
    std::erase_if(parts, [&](const Part &part) {
      return part.vertices.empty() || !isItsOwn(part.bodyIndex);
    });
    return parts;
  }

  // What pulls each body until the scene is told again.
  void takePulls(const PhPhysicsSceneSnapshot &snapshot) {
    if (!pulls.empty())
      mju_zero(data->xfrc_applied, 6 * model->nbody);
    pulls.clear();
    for (const auto &body : snapshot.bodies) {
      if (body.motion != PhPhysicsBodyMotion::Dynamic || !body.pull.isAny())
        continue;
      const auto record = bodiesById.find(body.bodyId);
      if (record != bodiesById.end() && record->second.bodyIndex > 0)
        pulls.push_back({record->second.bodyIndex, body.pull});
    }
    for (const auto &deformable : snapshot.deformables) {
      const auto found = deformablesById.find(deformable.deformableId);
      if (found == deformablesById.end() ||
          deformable.pulls.size() != deformable.vertices.size() ||
          std::ranges::none_of(deformable.pulls, &PhPhysicsPull::isAny))
        continue;
      DeformableRecord &record = found->second;
      if (record.parts.empty())
        record.parts = partsOf(deformable, record.flexIndex);
      for (const auto &part : record.parts) {
        PhPhysicsPull all;
        for (const uint32_t vertex : part.vertices) {
          const PhPhysicsPull &one = deformable.pulls[vertex];
          all.push += one.push;
          all.grip += one.grip;
          all.blow += one.blow;
        }
        const auto share = 1.0f / static_cast<float>(part.vertices.size());
        all.push *= share;
        all.grip *= share;
        all.blow *= share;
        if (all.isAny())
          pulls.push_back({part.bodyIndex, all});
      }
    }
  }

  // MuJoCo wakes what a force is applied to by itself.
  void applyPulls() {
    // A step leaves the velocities of bodies as they were before it, and wind
    // against those would swing.
    if (std::ranges::any_of(pulls, [](const Pulled &pulled) {
          return pulled.by.grip > 0.0f;
        })) {
      mj_kinematics(model, data);
      mj_comPos(model, data);
      mj_comVel(model, data);
    }
    for (const Pulled &pulled : pulls) {
      // Of the centre of mass.
      mjtNum velocity[6] = {};
      mj_objectVelocity(model, data, mjOBJ_BODY, pulled.bodyIndex, velocity, 0);
      const PhVector3f acceleration = toMujoco(
          phPhysicsPulled(pulled.by, toPhantom(toMujocoVector3(velocity + 3)),
                          model->opt.timestep));
      for (int axis = 0; axis < 3; ++axis)
        data->xfrc_applied[6 * pulled.bodyIndex + axis] =
            model->body_mass[pulled.bodyIndex] * acceleration[axis];
      const PhVector3f turned = toMujocoAxial(phPhysicsPulled(
          pulled.by.turning(), toPhantomAxial(toMujocoVector3(velocity)),
          model->opt.timestep));
      // By how heavy it is round each of its own axes.
      const mjtNum *const axes = data->ximat + 9 * pulled.bodyIndex;
      const mjtNum turning[3] = {turned.x(), turned.y(), turned.z()};
      mjtNum torque[3];
      mju_mulMatTVec3(torque, axes, turning);
      for (int axis = 0; axis < 3; ++axis)
        torque[axis] *= model->body_inertia[3 * pulled.bodyIndex + axis];
      mju_mulMatVec3(data->xfrc_applied + 6 * pulled.bodyIndex + 3, axes,
                     torque);
    }
  }

  // The least speed there is wakes what sleeps.
  void wakeAll() {
    if (!(model->opt.enableflags & mjENBL_SLEEP))
      return;
    for (int tree = 0; tree < model->ntree; ++tree)
      if (data->tree_asleep[tree] >= 0)
        data->qvel[model->tree_dofadr[tree]] = 1e-9;
  }

  // Fill in the collision meshes the XML names but does not spell out.
  bool attachMeshData(mjSpec *spec) {
    if (dumpingXml())
      return true;
    for (const auto &[name, mesh] : meshDataByName) {
      mjsMesh *element =
          mjs_asMesh(mjs_findElement(spec, mjOBJ_MESH, name.c_str()));
      if (!element) {
        PH_LOG_ERROR("MuJoCo world: mesh '{}' is missing from its model", name);
        return false;
      }
      mjs_setFloat(element->uservert, mesh.vertices.data(),
                   static_cast<int>(mesh.vertices.size()));
      if (!mesh.faces.empty())
        mjs_setInt(element->userface, mesh.faces.data(),
                   static_cast<int>(mesh.faces.size()));
    }
    return true;
  }
  std::unordered_map<const PhMujocoPluginSettingsResource *, std::string>
      pluginNames;
  std::unordered_map<const PhMujocoPluginSettingsResource *, std::string>
      sdfMeshNamesByPlugin;
  std::vector<std::pair<std::string, PhTransformf>> sdfGeoms;
  std::unordered_map<std::string, std::string> tactileMeshNamesBySensorId;
  std::unordered_map<std::string, std::string> tactileGeomNamesBySensorId;
  std::unordered_map<std::string, std::string> tactileSensorNamesById;
  std::unordered_map<std::string, PhPhysicsMaterialDesc> materialsById;
  std::unordered_map<std::string, std::vector<PhPhysicsColliderDesc>>
      collidersByBodyId;
  std::unordered_map<std::string, std::vector<PhPhysicsTactileSensorDesc>>
      tactileSensorsByBodyId;
  std::unordered_map<std::string, std::string> bodyNamesById;
  std::unordered_map<std::string, std::string> jointNamesById;
  std::unordered_map<std::string, std::string> tendonNamesById;
  std::unordered_map<std::string, std::string> actuatorNamesById;
  // Twist actuators as emitted: the actuator's name and the hinge it drives.
  std::vector<std::pair<std::string, std::string>> twistActuators;
  std::unordered_map<std::string, int> actuatorCtrlById;

  // A servo whose force range shrinks with its speed (noLoadSpeed): its range
  // at rest, set on the model before every substep for the speed it then has.
  struct SpeedLimit {
    int actuator = -1;
    mjtNum forceMin = 0.0;
    mjtNum forceMax = 0.0;
    mjtNum noLoadSpeed = 0.0;
  };
  std::vector<SpeedLimit> speedLimits;

  // The transmission's speed now: a joint's straight from its velocity, as
  // actuator_velocity holds the last step's until the next forward pass.
  mjtNum actuatorSpeed(int actuator) const {
    if (model->actuator_trntype[actuator] == mjTRN_JOINT) {
      const int joint = model->actuator_trnid[2 * actuator];
      if (joint >= 0 && (model->jnt_type[joint] == mjJNT_HINGE ||
                         model->jnt_type[joint] == mjJNT_SLIDE))
        return model->actuator_gear[6 * actuator] *
               data->qvel[model->jnt_dofadr[joint]];
    }
    return data->actuator_velocity[actuator];
  }

  // The torque-speed line of PhPhysicsActuatorDesc::noLoadSpeed: driving
  // with the motion, the force falls to none at no-load speed; against it the
  // motor brakes with up to the force it has at rest. Past no-load speed,
  // pushed from outside, it can only brake.
  void applySpeedLimits() {
    for (const SpeedLimit &limit : speedLimits) {
      const mjtNum slowdown = actuatorSpeed(limit.actuator) / limit.noLoadSpeed;
      const mjtNum low = std::min(limit.forceMin, limit.forceMax);
      const mjtNum high = std::max(limit.forceMin, limit.forceMax);
      mjtNum *range = model->actuator_forcerange + 2 * limit.actuator;
      range[0] = std::clamp(-limit.forceMin * (-1.0 - slowdown), low, high);
      range[1] = std::clamp(limit.forceMax * (1.0 - slowdown), low, high);
    }
  }
  std::unordered_map<std::string, GeomRecord> geomRecordsByName;
  std::unordered_map<std::string, std::string> geomNamesByColliderId;
  std::unordered_map<std::string, BodyRecord> bodiesById;
  std::unordered_map<std::string, std::string> deformableNamesById;
  std::unordered_map<std::string, DeformableRecord> deformablesById;
  std::unordered_map<std::string, TactileSensorRecord> tactileSensorsById;
  std::unordered_map<int, GeomRecord> geomRecordsById;
  std::vector<PhPhysicsContactEvent> contactEvents;
  std::vector<mjtNum> authoredDofDamping;
  struct Pulled {
    int bodyIndex;
    PhPhysicsPull by;
  };
  std::vector<Pulled> pulls;
  bool denseEqualityVolume = false;
  std::string topology;
  std::string shapes;     // shapesOf() the same
  uint64_t structure = 0; // of the snapshot it has
  Before before;
  std::unordered_map<std::string, Rest> restById;
  std::unordered_set<std::string> goingOn;            // bodies whose joints do
  std::unordered_map<std::string, size_t> placesById; // placesOf() each
  std::unordered_map<std::string, std::string> equalityNamesById;
  // Where the model's constants are worked out, the simulation left alone.
  std::unique_ptr<mjData, void (*)(mjData *)> scratch{nullptr, mj_deleteData};

  const char *actuatorTypeName(PhPhysicsActuatorType t) const {
    switch (t) {
    case PhPhysicsActuatorType::Position:
      return "position";
    case PhPhysicsActuatorType::Velocity:
      return "velocity";
    case PhPhysicsActuatorType::Muscle:
      return "muscle";
    default:
      return "motor";
    }
  }

  // Push the snapshot's actuator commands into MuJoCo's control vector.
  void applyControls(const PhPhysicsSceneSnapshot &snapshot) {
    if (!model || !data)
      return;
    speedLimits.clear();
    for (const auto &act : snapshot.actuators) {
      auto it = actuatorCtrlById.find(act.actuatorId);
      if (it == actuatorCtrlById.end() || it->second < 0 ||
          it->second >= model->nu)
        continue;
      float value = act.control;
      if (act.ctrlMin != act.ctrlMax)
        value = std::clamp(value, act.ctrlMin, act.ctrlMax);
      data->ctrl[it->second] = value;
      if (setsGainsAtRuntime(act)) {
        // The control law <position>, <velocity> and their general form all
        // compile to: gain kp (or kv), bias [bias, -kp, -kv].
        const bool position = act.type == PhPhysicsActuatorType::Position;
        const mjtNum kp = position ? act.gain : 0.0;
        const mjtNum kv = position ? act.damping : act.gain;
        model->actuator_gainprm[it->second * mjNGAIN] = position ? kp : kv;
        mjtNum *bias = model->actuator_biasprm + it->second * mjNBIAS;
        bias[1] = -kp;
        bias[2] = -kv;
        const bool limited = act.forceMin != act.forceMax;
        model->actuator_forcelimited[it->second] = limited ? 1 : 0;
        if (limited) {
          model->actuator_forcerange[2 * it->second] = act.forceMin;
          model->actuator_forcerange[2 * it->second + 1] = act.forceMax;
          if (act.noLoadSpeed > 0.0f)
            speedLimits.push_back(
                {it->second, act.forceMin, act.forceMax, act.noLoadSpeed});
        }
      }
      if (act.target == PhPhysicsActuatorTarget::Wrench) {
        mjtNum *gear = model->actuator_gear + 6 * it->second;
        const PhVector3f force = toMujoco(act.forceGear);
        const PhVector3f torque = toMujocoAxial(act.torqueGear);
        gear[0] = force.x();
        gear[1] = force.y();
        gear[2] = force.z();
        gear[3] = torque.x();
        gear[4] = torque.y();
        gear[5] = torque.z();
      }
    }
  }
};

PhMujocoWorld::PhMujocoWorld(const PhPhysicsWorldDesc &desc)
    : _impl(std::make_unique<Impl>(desc)) {}

PhMujocoWorld::~PhMujocoWorld() = default;

void PhMujocoWorld::rebuild(const PhPhysicsSceneSnapshot &snapshot) {
  _impl->rebuildFromSnapshot(snapshot, false);
}

void PhMujocoWorld::syncFromScene(const PhPhysicsSceneSnapshot &snapshot) {
  // Nothing but how the bodies move, and what moves them, is another.
  const bool isSame =
      snapshot.structure && snapshot.structure == _impl->structure;
  if (!isSame && !_impl->topologyMatches(snapshot)) {
    _impl->rebuildFromSnapshot(snapshot, true);
    _impl->kick(snapshot);
    return;
  }

  const bool otherGround = !isSame && _impl->hasOtherGround(snapshot);
  if (!isSame) {
    if (_impl->shapes == shapesOf(snapshot)) {
      _impl->buildMaps(snapshot);
    } else if (!_impl->changeShapes(snapshot)) {
      _impl->rebuildFromSnapshot(snapshot, true);
      _impl->kick(snapshot);
      return;
    }
  }
  _impl->structure = snapshot.structure;
  _impl->desc = snapshot.world;
  if (!_impl->model || !_impl->data)
    return;
  if (otherGround) {
    _impl->writeGrounds();
    _impl->wakeAll();
  }
  const PhVector3f gravity = toMujoco(snapshot.world.gravity);
  _impl->model->opt.gravity[0] = gravity.x();
  _impl->model->opt.gravity[1] = gravity.y();
  _impl->model->opt.gravity[2] = gravity.z();
  applySettings(*_impl->model, snapshot);
  if (!isSame) {
    _impl->applyBodyDamping(snapshot);
    _impl->watch(snapshot);
  }

  bool movedKinematicBody = false;
  for (const auto &body : snapshot.bodies) {
    if (body.motion != PhPhysicsBodyMotion::Kinematic)
      continue;
    const auto record = _impl->bodiesById.find(body.bodyId);
    if (record == _impl->bodiesById.end())
      continue;
    setMocapState(_impl->model, _impl->data, record->second.mocapId,
                  body.worldTransform);
    movedKinematicBody = true;
  }
  _impl->applyControls(snapshot);
  _impl->takePulls(snapshot);
  if (movedKinematicBody)
    mj_forward(_impl->model, _impl->data);
  _impl->kick(snapshot);
}

void PhMujocoWorld::step(double fixedDt) {
  if (!_impl->model || !_impl->data || fixedDt <= 0.0)
    return;

  // Decouple the physics timestep from the caller's frame time. Explicit
  // integration of stiff systems (e.g. buoyant balloons on limited tendons)
  // explodes at a coarse dt, so integrate at a bounded internal timestep near
  // MuJoCo's own default and take as many substeps as needed to cover the
  // frame. Dense edge-equality volumes are already shape constrained, so they
  // can use 2 ms without changing their topology.
  const double timestepLimit =
      _impl->denseEqualityVolume ? std::max(0.002, maximumTimestep(_impl->desc))
                                 : maximumTimestep(_impl->desc);
  const int substeps =
      phPhysicsSubstepCount(_impl->desc, fixedDt, timestepLimit);
  _impl->model->opt.timestep = fixedDt / static_cast<double>(substeps);
  for (int i = 0; i < substeps; ++i) {
    _impl->applySpeedLimits();
    _impl->applyPulls();
    mj_step(_impl->model, _impl->data);
    _impl->measure();
  }
  _impl->collectContacts();
}

void PhMujocoWorld::writeBack(PhPhysicsWriteBack &out) {
  if (!_impl->model || !_impl->data)
    return;

  _impl->hits.take(out.hits);
  for (auto &load : _impl->loads) {
    out.joints.push_back({load.jointId, load.force, load.torque});
    load.force = load.torque = 0.0f;
  }
  out.bodies.reserve(out.bodies.size() + _impl->bodiesById.size());
  for (auto &[_, record] : _impl->bodiesById) {
    if (record.motion == PhPhysicsBodyMotion::Static || record.bodyIndex < 0)
      continue;

    PhPhysicsBodyWriteBack &body = out.bodies.emplace_back();
    body.bodyId = record.bodyId;
    body.nodeId = record.nodeId;
    const PhVector3f nativePosition =
        toMujocoVector3(&_impl->data->xpos[3 * record.bodyIndex]);
    const PhQuaternionf nativeRotation =
        toMujocoQuaternion(&_impl->data->xquat[4 * record.bodyIndex]);
    body.worldTransform.setPosition(toPhantom(nativePosition));
    body.worldTransform.setRotation(toPhantom(nativeRotation));
    body.transformIsWorld = true;
    body.hasTransform = true;

    mjtNum velocity[6] = {};
    mj_objectVelocity(_impl->model, _impl->data, mjOBJ_BODY, record.bodyIndex,
                      velocity, 0);
    // For mjOBJ_BODY that is of its centre of mass; mjOBJ_XBODY is where it is.
    body.angularVelocity = toPhantomAxial(toMujocoVector3(velocity));
    body.linearVelocity = toPhantom(toMujocoVector3(velocity + 3));
    body.hasVelocity = true;
    record.saidPose = body.worldTransform;
    record.saidVelocity = body.linearVelocity;
    record.saidTurning = body.angularVelocity;
    record.isSaid = true;
  }
  for (const auto &[_, record] : _impl->deformablesById) {
    if (record.flexIndex < 0 || record.flexIndex >= _impl->model->nflex)
      continue;
    PhPhysicsDeformableWriteBack deformable;
    deformable.deformableId = record.deformableId;
    deformable.nodeId = record.nodeId;
    const int address = _impl->model->flex_vertadr[record.flexIndex];
    const int count = _impl->model->flex_vertnum[record.flexIndex];
    deformable.worldVertices.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i)
      deformable.worldVertices.push_back(toPhantom(
          toMujocoVector3(_impl->data->flexvert_xpos + 3 * (address + i))));
    out.deformables.push_back(std::move(deformable));
  }
  for (const auto &[_, record] : _impl->tactileSensorsById) {
    if (record.sensorIndex < 0 || record.sensorIndex >= _impl->model->nsensor)
      continue;
    PhPhysicsTactileSensorWriteBack sensor;
    sensor.sensorId = record.sensorId;
    sensor.nodeId = record.nodeId;
    const int address = _impl->model->sensor_adr[record.sensorIndex];
    const int count = _impl->model->sensor_dim[record.sensorIndex];
    sensor.values.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i)
      sensor.values.push_back(
          static_cast<float>(_impl->data->sensordata[address + i]));
    out.tactileSensors.push_back(std::move(sensor));
  }
}

PhPhysicsRaycastResult
PhMujocoWorld::raycast(const PhPhysicsRaycastQuery &query) {
  PhPhysicsRaycastResult result;
  if (!_impl->model || !_impl->data || query.distance <= 0.0f ||
      query.direction.squaredNorm() <= 0.0f)
    return result;

  const auto direction = query.direction.normalized();
  const PhVector3f nativeOrigin = toMujoco(query.origin);
  const PhVector3f nativeDirection = toMujoco(direction);
  const mjtNum origin[3] = {nativeOrigin.x(), nativeOrigin.y(),
                            nativeOrigin.z()};
  const mjtNum ray[3] = {nativeDirection.x(), nativeDirection.y(),
                         nativeDirection.z()};
  int geomId = -1;
  mjtNum normal[3] = {};
  const mjtNum distance = mj_ray(_impl->model, _impl->data, origin, ray,
                                 nullptr, 1, -1, &geomId, normal);
  if (distance < 0.0 || distance > query.distance || geomId < 0)
    return result;

  auto recordIt = _impl->geomRecordsById.find(geomId);
  if (recordIt == _impl->geomRecordsById.end())
    return result;

  result.hit = true;
  result.closest.bodyId = recordIt->second.bodyId;
  result.closest.nodeId = recordIt->second.nodeId;
  result.closest.colliderId = recordIt->second.colliderId;
  result.closest.distance = static_cast<float>(distance);
  result.closest.position = query.origin + direction * result.closest.distance;
  result.closest.normal = toPhantom(toMujocoVector3(normal));
  return result;
}

std::vector<PhPhysicsContactEvent> PhMujocoWorld::drainContactEvents() {
  auto events = std::move(_impl->contactEvents);
  _impl->contactEvents.clear();
  return events;
}
