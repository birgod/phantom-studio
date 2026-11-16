#include "command/calibration/PhApplyCalibrationCommand.hpp"

#include "command/property/PhSetPropertyCommand.hpp"
#include "core/PhLog.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhTransform.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/calibration/PhCalibrationBoardResource.hpp"
#include "resource/calibration/PhLensCalibratorResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhCalibrationBoardComponent3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"

#include <functional>

namespace {

PhCameraComponent3d *asCamera(PhObject *object) {
  return dynamic_cast<PhCameraComponent3d *>(object);
}

PhLensCalibratorResource *asCalibrator(PhObject *object) {
  return dynamic_cast<PhLensCalibratorResource *>(object);
}

// The node in `scene` holding this board, or null.
PhNode3d *nodeHolding(PhNode3d *node, const PhCalibrationBoardResource *board) {
  if (!node)
    return nullptr;
  for (auto *component : node->getComponents<PhCalibrationBoardComponent3d>())
    if (component->getBoard().get() == board)
      return node;
  for (PhNode3d *child : node->getChildren())
    if (PhNode3d *found = nodeHolding(child, board))
      return found;
  return nullptr;
}

} // namespace

PhApplyLensCalibrationCommand::PhApplyLensCalibrationCommand(PhObject *workflow,
                                                             PhObject *target)
    : _calibrator(PhRef<PhLensCalibratorResource>(asCalibrator(workflow))),
      _camera(asCamera(target)) {}

void PhApplyLensCalibrationCommand::execute() {
  PhCameraComponent3d *camera = _camera.get();
  if (!camera)
    return;
  auto *calibrator = _calibrator.get();
  if (!calibrator || !calibrator->hasSolution()) {
    PH_LOG_WARN("Apply Calibration: the Lens Calibrator has no solution yet.");
    return;
  }
  _previous =
      Optics{camera->getResolution(),     camera->getTypedFieldOfView(),
             camera->getTypedLensShift(), camera->getTypedPixelAspect(),
             camera->getDistortion(),     camera->getDistortionCoefficients()};
  camera->setIntrinsics(calibrator->getIntrinsics());
  _previousTarget = calibrator->getAppliedTo();
  calibrator->setAppliedTo(camera->getId());
}

void PhApplyLensCalibrationCommand::undo() {
  PhCameraComponent3d *camera = _camera.get();
  if (!camera || !_previous)
    return;
  camera->setResolution(_previous->resolution);
  camera->setFieldOfView(_previous->fieldOfView);
  camera->setLensShift(_previous->lensShift);
  camera->setPixelAspect(_previous->pixelAspect);
  camera->setDistortion(_previous->distortion);
  camera->setDistortionCoefficients(_previous->coefficients);
  _previous.reset();
  if (auto *calibrator = _calibrator.get())
    calibrator->setAppliedTo(_previousTarget);
}

PhPlaceCameraFromBoardCommand::PhPlaceCameraFromBoardCommand(PhObject *workflow,
                                                             PhObject *target)
    : _calibrator(PhRef<PhLensCalibratorResource>(asCalibrator(workflow))),
      _camera(asCamera(target)) {}

PhPlaceCameraFromBoardCommand::~PhPlaceCameraFromBoardCommand() = default;

void PhPlaceCameraFromBoardCommand::execute() {
  PhCameraComponent3d *camera = _camera.get();
  PhNode3d *node = camera ? camera->getNode() : nullptr;
  if (!node)
    return;
  if (_position) {
    _position->execute();
    _rotation->execute();
    if (auto *calibrator = _calibrator.get())
      calibrator->setAppliedTo(camera->getId());
    return;
  }
  auto *calibrator = _calibrator.get();
  if (!calibrator) {
    PH_LOG_WARN("Place From Board: no Lens Calibrator.");
    return;
  }
  // What the calibrator solved knows the lens; otherwise this camera's frame is
  // the best there is.
  const PhPoseSolution pose = calibrator->solveBoardPose(
      calibrator->hasSolution() ? calibrator->getIntrinsics()
                                : camera->getIntrinsics());
  if (!pose.solved) {
    PH_LOG_WARN("Place From Board: {}", pose.error);
    return;
  }

  PhMatrix4f boardWorld = PhMatrix4f::Identity();
  auto *scene = dynamic_cast<PhScene3d *>(node->getScene());
  if (scene)
    if (const PhNode3d *holder =
            nodeHolding(scene->getRootNode(), calibrator->getBoard().get()))
      boardWorld = holder->getWorldMatrix();

  const PhMatrix4f world =
      phCameraWorldFromPose(pose.opticalFromObject, boardWorld);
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
  _previousTarget = calibrator->getAppliedTo();
  calibrator->setAppliedTo(camera->getId());
}

void PhPlaceCameraFromBoardCommand::undo() {
  if (!_position)
    return;
  _rotation->undo();
  _position->undo();
  if (auto *calibrator = _calibrator.get())
    calibrator->setAppliedTo(_previousTarget);
}

PH_REGISTRATION {
  PhType<PhApplyLensCalibrationCommand>("ApplyLensCalibrationCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Calibration")
      .base_class<PhCommand>()
      .type_meta("label", std::string("Apply Calibration"))
      .constructor<PhObject *, PhObject *>()
      .params({"workflow", "target"});

  PhType<PhPlaceCameraFromBoardCommand>("PlaceCameraFromBoardCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Calibration")
      .base_class<PhCommand>()
      .type_meta("label", std::string("Place From Board"))
      .constructor<PhObject *, PhObject *>()
      .params({"workflow", "target"});
}
