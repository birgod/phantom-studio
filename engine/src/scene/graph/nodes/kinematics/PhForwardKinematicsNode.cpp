#include "scene/graph/nodes/kinematics/PhForwardKinematicsNode.hpp"

#include "core/PhTensor.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <numbers>

namespace {
constexpr double kDegree = std::numbers::pi / 180.0;

std::shared_ptr<PhVector3f> toFloat(const PhVector3d &v) {
  return std::make_shared<PhVector3f>(
      Eigen::Vector3f(v.toEigen().cast<float>()));
}
} // namespace

struct PhForwardKinematicsNode::Impl {
  uint64_t modelRevision = ~0ull;
  uint64_t jointsRevision = ~0ull;
};

PhForwardKinematicsNode::PhForwardKinematicsNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Forward Kinematics");
  addInput("joints", "tensor");
  addOutput("position", "vec3");
  addOutput("rotation", "vec3");
  addOutput("error", "string");
}

PhForwardKinematicsNode::~PhForwardKinematicsNode() = default;

void PhForwardKinematicsNode::process() {
  PhGraphPort *error = findOutput("error");
  const auto fail = [&](const std::string &why) {
    if (error)
      error->setValue(PhVariant(why));
  };
  const auto model = this->model();
  if (!model)
    return fail(problem());
  if (tipLink() < 0)
    return fail("Choose the tip: a node under the robot.");

  const PhGraphPort *joints = findInput("joints");
  if (_impl->modelRevision == modelRevision() &&
      _impl->jointsRevision == joints->revision())
    return;
  _impl->modelRevision = modelRevision();
  _impl->jointsRevision = joints->revision();

  std::vector<double> coordinates(static_cast<size_t>(model->coordinateCount()),
                                  0.0);
  if (const auto tensor = joints->value().getAs<PhTensor>();
      tensor && tensor->isValid())
    readCoordinates(*tensor, coordinates);
  const PhKinematicPose tip = model->forward(coordinates)[tipLink()];
  if (PhGraphPort *out = findOutput("position"))
    out->setValue(PhVariant(toFloat(tip.position)));
  if (PhGraphPort *out = findOutput("rotation"))
    out->setValue(PhVariant(toFloat(tip.rotation.toEulerYXZ() / kDegree)));
  fail("");
}

void PhForwardKinematicsNode::onStart() {
  PhKinematicsNode::onStart();
  _impl->modelRevision = ~0ull;
}

PH_REGISTRATION {
  PhType<PhForwardKinematicsNode>("ForwardKinematicsNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhKinematicsNode>()
      .type_meta(PhMeta::Category, "Kinematics");
}
