#include "command/calibration/PhPlaceFromPointsCommand.hpp"

#include "PhEngine.hpp"
#include "calibration/PhCalibration.hpp"
#include "calibration/PhCalibrationServer.hpp"
#include "calibration/PhCalibrationSolve.hpp"
#include "command/property/PhSetPropertyCommand.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectRegistry.hpp"
#include "math/PhTransform.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/calibration/PhPointAlignResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhProjectorComponent3d.hpp"

#include <cmath>
#include <format>
#include <vector>

namespace {

// A node's place, or one typed in: the anchor wins while it is there.
PhVector3f placeOf(const PhAlignPoint &point) {
  auto *object = PhObjectRegistry::resolve(point.anchor);
  auto *node = dynamic_cast<PhNode3d *>(object);
  if (auto *component = dynamic_cast<PhComponent3d *>(object))
    node = component->getNode();
  if (!node)
    return point.position;
  const PhMatrix4f world = node->getWorldMatrix();
  return PhVector3f(world(0, 3), world(1, 3), world(2, 3));
}

// The scene's axes to the convention a pose is solved in, as for a board.
PhVector3f toObject(const PhVector3f &world) {
  return PhVector3f(world.x(), -world.y(), world.z());
}

} // namespace

PhPlaceFromPointsCommand::PhPlaceFromPointsCommand(PhObject *workflow,
                                                   PhObject *target)
    : _workflow(workflow), _component(target) {}

PhPlaceFromPointsCommand::~PhPlaceFromPointsCommand() = default;

void PhPlaceFromPointsCommand::setLens(const PhCameraIntrinsics &lens) {
  PhObject *component = _component.get();
  if (auto *camera = dynamic_cast<PhCameraComponent3d *>(component))
    camera->setIntrinsics(lens);
  else if (auto *projector = dynamic_cast<PhProjectorComponent3d *>(component))
    projector->setIntrinsics(lens);
}

void PhPlaceFromPointsCommand::execute() {
  PhObject *component = _component.get();
  auto *camera = dynamic_cast<PhCameraComponent3d *>(component);
  auto *projector = dynamic_cast<PhProjectorComponent3d *>(component);
  PhNode3d *node = camera      ? camera->getNode()
                   : projector ? projector->getNode()
                               : nullptr;
  if (!node)
    return;
  auto *align = dynamic_cast<PhPointAlignResource *>(_workflow.get());
  if (!align) {
    PH_LOG_WARN("Place From Points: no Point Align to take it from.");
    return;
  }
  if (_position) {
    _position->execute();
    _rotation->execute();
    if (_lens)
      setLens(*_lens);
    align->setAppliedTo(component->getId());
    return;
  }

  PhCalibrationView view;
  const std::vector<PhAlignPoint> points = align->getPoints();
  for (const PhAlignPoint &point : points) {
    view.objectPoints.push_back(toObject(placeOf(point)));
    view.imagePoints.push_back(point.pixel);
  }
  const PhVector2i picture = align->getPictureSize();
  const int width = picture.x();
  const int height = picture.y();
  const PhCameraIntrinsics current =
      camera ? camera->getIntrinsics() : projector->getIntrinsics();

  PhCameraIntrinsics lens;
  PhMatrix4f pose = PhMatrix4f::Identity();
  std::string failure;
  if (align->getSolveLens()) {
    const PhProjectionSolution solved =
        phSolveProjection(view.objectPoints, view.imagePoints, width, height);
    if (solved.solved) {
      lens = solved.intrinsics;
      pose = solved.opticalFromObject;
    } else {
      failure = solved.error;
    }
  } else {
    lens = current.resized(width, height);
    auto *server = PhEngine::getInstance().findSubsystem<PhCalibrationServer>();
    const PhPoseSolution solved =
        server ? server->solvePose(lens, view) : PhPoseSolution{};
    if (solved.solved)
      pose = solved.opticalFromObject;
    else
      failure = server ? solved.error : "nothing here can solve a pose";
  }
  if (!failure.empty()) {
    align->report(PhDiagnostic::error("Not placed: " + failure + "."), {});
    PH_LOG_WARN("Place From Points: {}", failure);
    return;
  }

  std::vector<double> errors;
  double sum = 0.0;
  for (size_t i = 0; i < view.objectPoints.size(); ++i) {
    const PhVector3f &o = view.objectPoints[i];
    const Eigen::Vector4f seen =
        pose.toEigen() * Eigen::Vector4f(o.x(), o.y(), o.z(), 1.0f);
    const PhVector2f pixel =
        lens.project(PhVector3f(seen.x(), seen.y(), seen.z()));
    const double error = std::hypot(pixel.x() - view.imagePoints[i].x(),
                                    pixel.y() - view.imagePoints[i].y());
    errors.push_back(error);
    sum += error * error;
  }
  align->report(PhDiagnostic::ok(std::format(
                    "Placed from {} points: {:.2f} px.", errors.size(),
                    std::sqrt(sum / static_cast<double>(errors.size())))),
                errors);

  // The solution is where the lens's centre is; a node with a lens asset has it
  // some way along its axis.
  const PhMatrix4f eyeInNode(
      node->getWorldMatrix().inverse() *
      (camera ? camera->getEyeMatrix() : projector->getEyeMatrix()));
  const PhMatrix4f world(phCameraWorldFromPose(pose, PhMatrix4f::Identity()) *
                         eyeInNode.inverse());
  const PhMatrix4f local =
      node->getParent()
          ? PhMatrix4f(node->getParent()->getWorldMatrix().inverse() * world)
          : world;
  const PhTransformf transform(local);
  _position = std::make_unique<PhSetPropertyCommand>(
      node, "position",
      PhVariant(std::make_shared<PhVector3f>(transform.position())));
  _rotation = std::make_unique<PhSetPropertyCommand>(
      node, "rotation",
      PhVariant(std::make_shared<PhQuaternionf>(transform.rotation())));
  _position->execute();
  _rotation->execute();
  if (align->getSolveLens()) {
    _lens = lens;
    _previousLens = current;
    setLens(lens);
  }
  _previousTarget = align->getAppliedTo();
  align->setAppliedTo(component->getId());
}

void PhPlaceFromPointsCommand::undo() {
  if (!_position)
    return;
  _rotation->undo();
  _position->undo();
  if (_previousLens)
    setLens(*_previousLens);
  if (auto *align = dynamic_cast<PhPointAlignResource *>(_workflow.get()))
    align->setAppliedTo(_previousTarget);
}

PH_REGISTRATION {
  PhType<PhPlaceFromPointsCommand>("PlaceFromPointsCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Calibration")
      .base_class<PhCommand>()
      .type_meta("label", std::string("Place From Points"))
      .constructor<PhObject *, PhObject *>()
      .params({"workflow", "target"});
}
