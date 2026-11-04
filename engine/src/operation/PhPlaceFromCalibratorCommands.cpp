#include "PhPlaceFromCalibratorCommands.hpp"
#include "PhCalibration.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhHandEyeCalibratorResource.hpp"
#include "PhLensCalibratorResource.hpp"
#include "PhLidarCameraCalibratorResource.hpp"
#include "PhLog.hpp"
#include "PhNode3d.hpp"
#include "PhProjectorCalibratorResource.hpp"
#include "PhProjectorComponent3d.hpp"
#include "PhReflection.hpp"
#include "PhScene3d.hpp"
#include "PhSensorComponent3d.hpp"
#include "PhSetPropertyCommand.hpp"
#include "PhTrackedPoseComponent3d.hpp"
#include "PhTransform.hpp"

namespace {

// The camera in this scene the calibrator looks through: the one with its Lens
// Calibrator on it. Null when no camera says so.
PhCameraComponent3d *cameraUsing(const PhNode3d *node,
                                 const PhLensCalibratorResource *lens) {
  if (!node || !lens)
    return nullptr;
  if (auto *camera = node->getComponent<PhCameraComponent3d>();
      camera && camera->getCalibrator().get() == lens)
    return camera;
  for (const PhNode3d *child : node->getChildren())
    if (auto *found = cameraUsing(child, lens))
      return found;
  return nullptr;
}

// Where the camera's lens is in the world: the origin if the scene has no
// camera to say, as a pose with no board in the scene has its board there.
PhMatrix4f cameraEye(const PhNode3d &node, const PhLensCalibratorResource *lens,
                     const char *what) {
  const auto *scene = dynamic_cast<const PhScene3d *>(node.getScene());
  if (auto *camera = scene ? cameraUsing(scene->getRootNode(), lens) : nullptr)
    return camera->getEyeMatrix();
  PH_LOG_WARN("{}: no camera in the scene has this Lens Calibrator; taking the "
              "camera to be at the origin.",
              what);
  return PhMatrix4f::Identity();
}

} // namespace

PhPlaceFromCalibratorCommand::PhPlaceFromCalibratorCommand(PhObject *component)
    : _component(component) {}

PhPlaceFromCalibratorCommand::~PhPlaceFromCalibratorCommand() = default;

void PhPlaceFromCalibratorCommand::execute() {
  PhObject *component = _component.get();
  PhNode3d *node = component ? nodeOf(*component) : nullptr;
  if (!node)
    return;
  if (!_position) {
    PhMatrix4f world;
    if (!work(*component, world))
      return;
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
  }
  _position->execute();
  _rotation->execute();
  apply(*component, true);
}

void PhPlaceFromCalibratorCommand::undo() {
  PhObject *component = _component.get();
  if (!_position || !component)
    return;
  apply(*component, false);
  _rotation->undo();
  _position->undo();
}

PhNode3d *
PhApplyProjectorCalibrationCommand::nodeOf(PhObject &component) const {
  auto *projector = dynamic_cast<PhProjectorComponent3d *>(&component);
  return projector ? projector->getNode() : nullptr;
}

bool PhApplyProjectorCalibrationCommand::work(PhObject &component,
                                              PhMatrix4f &world) {
  auto *projector = dynamic_cast<PhProjectorComponent3d *>(&component);
  auto calibrator = projector->getCalibrator();
  if (!calibrator.get() || !calibrator->hasSolution()) {
    PH_LOG_WARN("Apply Calibration: the projector's calibrator has no answer.");
    return false;
  }
  PhNode3d *node = projector->getNode();
  const PhMatrix4f eye(phCameraWorldFromPose(
      calibrator->getOpticalFromCamera(),
      cameraEye(*node, calibrator->getLensCalibrator().get(),
                "Apply Calibration")));
  // The lens's centre is what was solved; a lens asset puts it along the node.
  const PhMatrix4f eyeInNode(node->getWorldMatrix().inverse() *
                             projector->getEyeMatrix());
  world = PhMatrix4f(eye * eyeInNode.inverse());
  _lens = calibrator->getIntrinsics();
  _previous = projector->getIntrinsics();
  return true;
}

void PhApplyProjectorCalibrationCommand::apply(PhObject &component, bool done) {
  auto *projector = dynamic_cast<PhProjectorComponent3d *>(&component);
  if (const auto &lens = done ? _lens : _previous)
    projector->setIntrinsics(*lens);
}

PhNode3d *PhPlaceCameraOnCarrierCommand::nodeOf(PhObject &component) const {
  auto *camera = dynamic_cast<PhCameraComponent3d *>(&component);
  return camera ? camera->getNode() : nullptr;
}

bool PhPlaceCameraOnCarrierCommand::work(PhObject &component,
                                         PhMatrix4f &world) {
  auto *camera = dynamic_cast<PhCameraComponent3d *>(&component);
  auto calibrator = camera->getHandEye();
  if (!calibrator.get() || !calibrator->hasSolution()) {
    PH_LOG_WARN("Place On Carrier: the camera's calibrator has no answer.");
    return false;
  }
  PhNode3d *node = camera->getNode();
  if (node->getComponent<PhTrackedPoseComponent3d>()) {
    // It would be overwritten every step: the offset goes on a child.
    PH_LOG_WARN("Place On Carrier: this node follows the tracker itself. Put "
                "the camera on a child of the node that follows it.");
    return false;
  }
  const PhMatrix4f carrier = node->getParent()
                                 ? node->getParent()->getWorldMatrix()
                                 : PhMatrix4f(PhMatrix4f::Identity());
  const PhMatrix4f eyeInNode(node->getWorldMatrix().inverse() *
                             camera->getEyeMatrix());
  world = PhMatrix4f(carrier * calibrator->getCameraInCarrier() *
                     eyeInNode.inverse());
  return true;
}

PhNode3d *
PhPlaceScannerFromCalibratorCommand::nodeOf(PhObject &component) const {
  auto *sensor = dynamic_cast<PhSensorComponent3d *>(&component);
  return sensor ? sensor->getNode() : nullptr;
}

bool PhPlaceScannerFromCalibratorCommand::work(PhObject &component,
                                               PhMatrix4f &world) {
  auto *sensor = dynamic_cast<PhSensorComponent3d *>(&component);
  auto calibrator = sensor->getCameraCalibrator();
  if (!calibrator.get() || !calibrator->hasSolution()) {
    PH_LOG_WARN("Place From Camera: the sensor's calibrator has no answer.");
    return false;
  }
  world = phCameraWorldFromPose(
      PhMatrix4f(calibrator->getCameraFromDevice().inverse()),
      cameraEye(*sensor->getNode(), calibrator->getLensCalibrator().get(),
                "Place From Camera"));
  return true;
}

PH_REGISTRATION {
  PhType<PhPlaceFromCalibratorCommand>("PlaceFromCalibratorCommand")
      .module("Operation")
      .base_class<PhCommand>();

  PhType<PhApplyProjectorCalibrationCommand>("ApplyProjectorCalibrationCommand")
      .module("Operation")
      .base_class<PhPlaceFromCalibratorCommand>()
      .type_meta("label", std::string("Apply Calibration"))
      .constructor<PhObject *>()
      .params({"component"});

  PhType<PhPlaceCameraOnCarrierCommand>("PlaceCameraOnCarrierCommand")
      .module("Operation")
      .base_class<PhPlaceFromCalibratorCommand>()
      .type_meta("label", std::string("Place On Carrier"))
      .constructor<PhObject *>()
      .params({"component"});

  PhType<PhPlaceScannerFromCalibratorCommand>(
      "PlaceScannerFromCalibratorCommand")
      .module("Operation")
      .base_class<PhPlaceFromCalibratorCommand>()
      .type_meta("label", std::string("Place From Camera"))
      .constructor<PhObject *>()
      .params({"component"});
}
