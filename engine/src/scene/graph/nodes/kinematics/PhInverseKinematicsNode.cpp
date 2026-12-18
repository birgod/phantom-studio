#include "scene/graph/nodes/kinematics/PhInverseKinematicsNode.hpp"

#include "PhEngine.hpp"
#include "core/PhTensor.hpp"
#include "graph/PhGraphPort.hpp"
#include "kinematics/PhKinematicsProvider.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhReflection.hpp"

#include <numbers>

namespace {
constexpr double kDegree = std::numbers::pi / 180.0;
}

struct PhInverseKinematicsNode::Impl {
  double rotationWeight = 0.0;
  double tolerance = 0.001;
  double angleTolerance = 1.0;
  std::string provider;
  uint64_t settings = 0;

  std::unique_ptr<PhKinematicsSolver> solver;
  std::shared_ptr<const PhKinematicModel> solved; // what solver was made for
  std::string solverProvider;
  std::vector<double> last;
  // What the last solve was for; a solve again only when one of them moves.
  uint64_t modelRevision = ~0ull;
  uint64_t settingsSeen = ~0ull;
  uint64_t positionRevision = ~0ull;
  uint64_t rotationRevision = ~0ull;
};

PhInverseKinematicsNode::PhInverseKinematicsNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Inverse Kinematics");
  addInput("position", "vec3");
  addInput("rotation", "vec3");
  addInput("seed", "tensor");
  addOutput("joints", "tensor");
  addOutput("reached", "bool");
  addOutput("positionError", "number");
  addOutput("rotationError", "number");
  addOutput("error", "string");
}

PhInverseKinematicsNode::~PhInverseKinematicsNode() = default;

double PhInverseKinematicsNode::rotationWeight() const {
  return _impl->rotationWeight;
}
void PhInverseKinematicsNode::setRotationWeight(double weight) {
  _impl->rotationWeight = std::max(weight, 0.0);
  ++_impl->settings;
  notifyPropertyChanged("rotationWeight");
}
double PhInverseKinematicsNode::tolerance() const { return _impl->tolerance; }
void PhInverseKinematicsNode::setTolerance(double metres) {
  _impl->tolerance = std::max(metres, 1e-6);
  ++_impl->settings;
  notifyPropertyChanged("tolerance");
}
double PhInverseKinematicsNode::angleTolerance() const {
  return _impl->angleTolerance;
}
void PhInverseKinematicsNode::setAngleTolerance(double degrees) {
  _impl->angleTolerance = std::max(degrees, 1e-4);
  ++_impl->settings;
  notifyPropertyChanged("angleTolerance");
}
const std::string &PhInverseKinematicsNode::provider() const {
  return _impl->provider;
}
void PhInverseKinematicsNode::setProvider(const std::string &name) {
  _impl->provider = name;
  ++_impl->settings;
  notifyPropertyChanged("provider");
}

void PhInverseKinematicsNode::process() {
  Impl &impl = *_impl;
  PhGraphPort *error = findOutput("error");
  const auto fail = [&](const std::string &why) {
    if (error)
      error->setValue(PhVariant(why));
  };

  const auto kinematicModel = model();
  if (!kinematicModel)
    return fail(problem());
  if (impl.solved != kinematicModel || impl.solverProvider != impl.provider) {
    impl.solver = phCreateKinematicsSolver(*kinematicModel, impl.provider);
    impl.solved = kinematicModel;
    impl.solverProvider = impl.provider;
    // An edited robot of the same joints goes on from where it was.
    if (impl.last.size() !=
        static_cast<size_t>(kinematicModel->coordinateCount()))
      impl.last.assign(static_cast<size_t>(kinematicModel->coordinateCount()),
                       0.0);
  }
  if (!impl.solver)
    return fail("No kinematics provider \"" + impl.provider +
                "\" that can solve this robot.");
  if (tipLink() < 0)
    return fail("Choose the tip: a node under the robot.");

  const PhGraphPort *position = findInput("position");
  const PhGraphPort *rotation = findInput("rotation");
  const auto target =
      position ? position->value().getAs<PhVector3f>() : nullptr;
  if (!target)
    return fail("Give the place for the tip to reach.");
  if (impl.modelRevision == modelRevision() &&
      impl.settingsSeen == impl.settings &&
      impl.positionRevision == position->revision() &&
      impl.rotationRevision == rotation->revision())
    return;
  impl.modelRevision = modelRevision();
  impl.settingsSeen = impl.settings;
  impl.positionRevision = position->revision();
  impl.rotationRevision = rotation->revision();

  PhIkRequest request;
  request.seed = impl.last;
  if (const PhGraphPort *seed = findInput("seed"))
    if (const auto tensor = seed->value().getAs<PhTensor>();
        tensor && tensor->isValid())
      readCoordinates(*tensor, request.seed);
  PhIkTarget goal;
  goal.link = tipLink();
  goal.position = PhVector3d(Eigen::Vector3d(target->toEigen().cast<double>()));
  if (const auto euler = rotation->value().getAs<PhVector3f>())
    goal.rotation = PhQuaterniond::fromEulerYXZ(
        PhVector3d(Eigen::Vector3d(euler->toEigen().cast<double>() * kDegree)));
  goal.rotationWeight = impl.rotationWeight;
  request.targets.push_back(goal);
  request.positionTolerance = impl.tolerance;
  request.rotationTolerance = impl.angleTolerance * kDegree;

  const PhIkResult result = impl.solver->solve(request);
  impl.last = result.coordinates;
  if (PhGraphPort *out = findOutput("joints"))
    out->setValue(PhVariant(coordinatesTensor(result.coordinates)));
  if (PhGraphPort *out = findOutput("reached"))
    out->setValue(PhVariant(result.reached));
  if (PhGraphPort *out = findOutput("positionError"))
    out->setValue(PhVariant(result.positionError));
  if (PhGraphPort *out = findOutput("rotationError"))
    out->setValue(PhVariant(result.rotationError / kDegree));
  fail(result.reached ? "" : "The tip cannot reach the target.");
}

void PhInverseKinematicsNode::onStart() {
  PhKinematicsNode::onStart();
  _impl->solver.reset();
  _impl->solved.reset();
  _impl->modelRevision = ~0ull;
}

PH_REGISTRATION {
  PhType<PhInverseKinematicsNode>("InverseKinematicsNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhKinematicsNode>()
      .type_meta(PhMeta::Category, "Kinematics")
      .property("rotationWeight", &PhInverseKinematicsNode::rotationWeight,
                &PhInverseKinematicsNode::setRotationWeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How much the tip's rotation matters: 0 only where it is, 1 a "
            "radian off as much as the robot's reach off. An arm of fewer than "
            "six joints cannot match every rotation.")
      .property("tolerance", &PhInverseKinematicsNode::tolerance,
                &PhInverseKinematicsNode::setTolerance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "Close enough, in metres.")
      .property("angleTolerance", &PhInverseKinematicsNode::angleTolerance,
                &PhInverseKinematicsNode::setAngleTolerance)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Close enough for the rotation, in degrees, when it is asked for.")
      .property(
          "provider",
          [](const PhInverseKinematicsNode &n) { return n.provider(); },
          [](PhInverseKinematicsNode &n, const std::string &v) {
            n.setProvider(v);
          })
      .meta(PhMeta::ProviderKind, "kinematics")
      .meta(PhMeta::Description,
            "The solver, by name (ProviderServer.getNames(\"kinematics\")); "
            "empty is "
            "the engine's own.");
}
