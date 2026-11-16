#include "command/calibration/PhPlaceFromCalibratorCommands.hpp"

#include "PhEngine.hpp"
#include "calibration/PhCalibration.hpp"
#include "calibration/PhCalibrationServer.hpp"
#include "calibration/PhCalibrationSolve.hpp"
#include "command/property/PhSetPropertyCommand.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectRegistry.hpp"
#include "math/PhTransform.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/calibration/PhCameraPairCalibratorResource.hpp"
#include "resource/calibration/PhHandEyeCalibratorResource.hpp"
#include "resource/calibration/PhLensCalibratorResource.hpp"
#include "resource/calibration/PhLidarCameraCalibratorResource.hpp"
#include "resource/calibration/PhMultiCameraCalibratorResource.hpp"
#include "resource/calibration/PhProjectorCalibratorResource.hpp"
#include "resource/calibration/PhStructuredLightResource.hpp"
#include "resource/workflow/PhWorkflowResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhProjectionScan3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhProjectorComponent3d.hpp"
#include "scene/3d/components/PhSensorComponent3d.hpp"
#include "scene/3d/components/PhTrackedPoseComponent3d.hpp"

namespace {

// The camera in this scene the calibrator looks through: the one its Lens
// Calibrator was last applied to. Null when it is not in this scene.
PhCameraComponent3d *cameraUsing(const PhNode3d *node,
                                 const PhLensCalibratorResource *lens) {
  if (!node || !lens)
    return nullptr;
  if (auto *camera = node->getComponent<PhCameraComponent3d>();
      camera && camera->getId() == lens->getAppliedTo())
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
  PH_LOG_WARN("{}: the Lens Calibrator was not applied to a camera in this "
              "scene; taking the camera to be at the origin.",
              what);
  return PhMatrix4f::Identity();
}

// The node standing where a scan's camera stood, in the scene.
const PhNode3d *scanCameraOf(const PhStructuredLightResource &scanner) {
  return dynamic_cast<const PhNode3d *>(
      PhObjectRegistry::resolve(scanner.getScanCamera()));
}

} // namespace

PhPlaceFromCalibratorCommand::PhPlaceFromCalibratorCommand(PhObject *workflow,
                                                           PhObject *target)
    : _workflow(workflow), _component(target) {}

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
  if (auto *tool = workflow<PhWorkflowResource>()) {
    _previousTarget = tool->getAppliedTo();
    tool->setAppliedTo(component->getId());
  }
}

void PhPlaceFromCalibratorCommand::undo() {
  PhObject *component = _component.get();
  if (!_position || !component)
    return;
  apply(*component, false);
  _rotation->undo();
  _position->undo();
  if (auto *tool = workflow<PhWorkflowResource>())
    tool->setAppliedTo(_previousTarget);
}

PhNode3d *PhPlaceProjectorFromScanCommand::nodeOf(PhObject &component) const {
  auto *projector = dynamic_cast<PhProjectorComponent3d *>(&component);
  return projector ? projector->getNode() : nullptr;
}

bool PhPlaceProjectorFromScanCommand::work(PhObject &component,
                                           PhMatrix4f &world) {
  // A place from every part of what was seen, with some rays to spare for those
  // the model is wrong about.
  constexpr size_t kRays = 3000;
  constexpr const char *kName = "Place From Scan";
  auto *projector = dynamic_cast<PhProjectorComponent3d *>(&component);
  PhNode3d *node = projector->getNode();
  auto *scene = dynamic_cast<PhScene3d *>(node->getScene());
  auto *scanner = workflow<PhStructuredLightResource>();
  const PhNode3d *camera = scanner ? scanCameraOf(*scanner) : nullptr;
  if (!scene || !scanner || !camera) {
    PH_LOG_WARN("{}: the Structured Light has no camera in the scene: Set Scan "
                "Camera on it first.",
                kName);
    return false;
  }
  const PhProjectionSamples samples = scanner->getSamples();
  const PhScanTrace trace = phTraceScan(*scene, *camera, samples, kRays);
  if (!trace.error.empty()) {
    PH_LOG_WARN("{}: {}.", kName, trace.error);
    return false;
  }
  // The pose is of an object in the optical convention, and a scene's y is the
  // other way (phCameraWorldFromPose).
  std::vector<PhVector3f> objects;
  std::vector<PhVector2f> pixels;
  objects.reserve(trace.hits.size());
  pixels.reserve(trace.hits.size());
  for (const PhScanHit &hit : trace.hits) {
    objects.emplace_back(hit.world.x(), -hit.world.y(), hit.world.z());
    pixels.push_back(hit.projector);
  }

  PhMatrix4f pose;
  double rms = 0.0;
  size_t agreed = 0;
  if (scanner->getScanSolvesLens()) {
    const PhProjectionSolution solution = phSolveProjectionAllowingStrays(
        objects, pixels, samples.projectorWidth, samples.projectorHeight);
    if (!solution.solved) {
      PH_LOG_WARN("{}: {} of {} rays hit the model, and no lens fits them: {}.",
                  kName, trace.hits.size(), trace.rays, solution.error);
      return false;
    }
    pose = solution.opticalFromObject;
    rms = solution.rms;
    agreed = objects.size();
    _lens = solution.intrinsics;
    _previous = projector->getIntrinsics();
  } else {
    auto *server = PhEngine::getInstance().findSubsystem<PhCalibrationServer>();
    if (!server || !server->hasProvider()) {
      PH_LOG_WARN("{}: nothing here can solve: enable the OpenCV plugin.",
                  kName);
      return false;
    }
    PhCalibrationView view;
    view.objectPoints = std::move(objects);
    view.imagePoints = std::move(pixels);
    const PhPoseSolution solution = server->solvePoseAllowingStrays(
        projector->getIntrinsics().resized(samples.projectorWidth,
                                           samples.projectorHeight),
        view);
    if (!solution.solved) {
      PH_LOG_WARN("{}: {} of {} rays hit the model, and no place fits them: "
                  "{}.",
                  kName, trace.hits.size(), trace.rays, solution.error);
      return false;
    }
    pose = solution.opticalFromObject;
    rms = solution.rms;
    agreed = solution.inliers;
  }
  PH_LOG_INFO("{}: {} rays, {} on the model, {} agreeing to {:.2f} px.", kName,
              trace.rays, trace.hits.size(), agreed, rms);

  const PhMatrix4f eye(phCameraWorldFromPose(pose, PhMatrix4f::Identity()));
  const PhMatrix4f eyeInNode(node->getWorldMatrix().inverse() *
                             projector->getEyeMatrix());
  world = PhMatrix4f(eye * eyeInNode.inverse());
  return true;
}

void PhPlaceProjectorFromScanCommand::apply(PhObject &component, bool done) {
  auto *projector = dynamic_cast<PhProjectorComponent3d *>(&component);
  if (projector && _lens && _previous)
    projector->setIntrinsics(done ? *_lens : *_previous);
}

PhBakeScanToUvCommand::PhBakeScanToUvCommand(PhObject *workflow,
                                             PhObject *target)
    : _workflow(workflow), _component(target) {}

void PhBakeScanToUvCommand::execute() {
  // Dense: a warp's grid is fitted from those nearest each node.
  constexpr size_t kRays = 20000;
  constexpr const char *kName = "Bake Scan To UV";
  auto *projector = dynamic_cast<PhProjectorComponent3d *>(_component.get());
  if (!projector || !projector->getNode())
    return;
  auto *scanner = dynamic_cast<PhStructuredLightResource *>(_workflow.get());
  if (!scanner)
    return;
  if (!_worked) {
    const PhNode3d *camera = scanCameraOf(*scanner);
    auto *scene = dynamic_cast<PhScene3d *>(projector->getNode()->getScene());
    if (!scene || !camera) {
      PH_LOG_WARN("{}: the Structured Light has no camera in the scene: Set "
                  "Scan Camera on it first.",
                  kName);
      return;
    }
    const PhScanTrace trace =
        phTraceScan(*scene, *camera, scanner->getSamples(), kRays);
    if (!trace.error.empty()) {
      PH_LOG_WARN("{}: {}.", kName, trace.error);
      return;
    }
    if (trace.hits.empty()) {
      PH_LOG_WARN("{}: none of {} rays hit the model.", kName, trace.rays);
      return;
    }
    _points.reserve(trace.hits.size() * 4);
    for (const PhScanHit &hit : trace.hits)
      _points.insert(_points.end(), {hit.uv.x(), hit.uv.y(), hit.projector.x(),
                                     hit.projector.y()});
    _previous = scanner->getSurfacePoints();
    _worked = true;
    PH_LOG_INFO("{}: {} rays, {} on the model.", kName, trace.rays,
                trace.hits.size());
  }
  scanner->setSurfacePoints(_points);
}

void PhBakeScanToUvCommand::undo() {
  auto *scanner = dynamic_cast<PhStructuredLightResource *>(_workflow.get());
  if (_worked && scanner)
    scanner->setSurfacePoints(_previous);
}

PhNode3d *
PhApplyProjectorCalibrationCommand::nodeOf(PhObject &component) const {
  auto *projector = dynamic_cast<PhProjectorComponent3d *>(&component);
  return projector ? projector->getNode() : nullptr;
}

bool PhApplyProjectorCalibrationCommand::work(PhObject &component,
                                              PhMatrix4f &world) {
  auto *projector = dynamic_cast<PhProjectorComponent3d *>(&component);
  auto *calibrator = workflow<PhProjectorCalibratorResource>();
  if (!calibrator || !calibrator->hasSolution()) {
    PH_LOG_WARN("Apply Calibration: the Projector Calibrator has no answer.");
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
  auto *calibrator = workflow<PhHandEyeCalibratorResource>();
  if (!calibrator || !calibrator->hasSolution()) {
    PH_LOG_WARN("Place On Carrier: the Hand-Eye Calibrator has no answer.");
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

PhNode3d *PhPlaceCameraFromPairCommand::nodeOf(PhObject &component) const {
  auto *camera = dynamic_cast<PhCameraComponent3d *>(&component);
  return camera ? camera->getNode() : nullptr;
}

bool PhPlaceCameraFromPairCommand::work(PhObject &component,
                                        PhMatrix4f &world) {
  constexpr const char *kName = "Place From Pair";
  auto *camera = dynamic_cast<PhCameraComponent3d *>(&component);
  auto *pair = workflow<PhCameraPairCalibratorResource>();
  if (!pair || !pair->hasSolution()) {
    PH_LOG_WARN("{}: the Camera Pair Calibrator has no answer.", kName);
    return false;
  }
  const auto first = pair->getFirstLens();
  if (first.get() && first->getAppliedTo() == camera->getId()) {
    // It is the camera the other is placed from.
    PH_LOG_WARN("{}: this is the pair's first camera. Place the second one "
                "from it.",
                kName);
    return false;
  }
  PhNode3d *node = camera->getNode();
  const PhMatrix4f eye(phCameraWorldFromPose(
      pair->getSecondFromFirst(), cameraEye(*node, first.get(), kName)));
  const PhMatrix4f eyeInNode(node->getWorldMatrix().inverse() *
                             camera->getEyeMatrix());
  world = PhMatrix4f(eye * eyeInNode.inverse());
  return true;
}

PhNode3d *PhPlaceCameraFromGroupCommand::nodeOf(PhObject &component) const {
  auto *camera = dynamic_cast<PhCameraComponent3d *>(&component);
  return camera ? camera->getNode() : nullptr;
}

bool PhPlaceCameraFromGroupCommand::work(PhObject &component,
                                         PhMatrix4f &world) {
  constexpr const char *kName = "Place From Multi-Camera";
  auto *camera = dynamic_cast<PhCameraComponent3d *>(&component);
  auto *group = workflow<PhMultiCameraCalibratorResource>();
  if (!group || !group->hasSolution()) {
    PH_LOG_WARN("{}: the Multi-Camera Calibrator has no answer.", kName);
    return false;
  }
  const auto lenses = group->getLenses();
  int index = -1;
  for (size_t i = 0; i < lenses.size(); ++i)
    if (lenses[i] && lenses[i]->getAppliedTo() == camera->getId())
      index = static_cast<int>(i);
  if (index < 0) {
    PH_LOG_WARN("{}: none of the Multi-Camera Calibrator's lenses was applied "
                "to this camera (Apply Calibration on its Lens Calibrator).",
                kName);
    return false;
  }
  if (index == 0) {
    PH_LOG_WARN("{}: this is the first camera, which the others are placed "
                "from.",
                kName);
    return false;
  }
  PhNode3d *node = camera->getNode();
  const PhMatrix4f eye(phCameraWorldFromPose(
      group->getFromFirst(index),
      cameraEye(*node, lenses.empty() ? nullptr : lenses.front().get(),
                kName)));
  const PhMatrix4f eyeInNode(node->getWorldMatrix().inverse() *
                             camera->getEyeMatrix());
  world = PhMatrix4f(eye * eyeInNode.inverse());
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
  auto *calibrator = workflow<PhLidarCameraCalibratorResource>();
  if (!calibrator || !calibrator->hasSolution()) {
    PH_LOG_WARN(
        "Place From Camera: the LiDAR Camera Calibrator has no answer.");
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
      .module("Command")
      .type_meta(PhMeta::Category, "Calibration")
      .base_class<PhCommand>();

  PhType<PhPlaceProjectorFromScanCommand>("PlaceProjectorFromScanCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Calibration")
      .base_class<PhPlaceFromCalibratorCommand>()
      .type_meta("label", std::string("Place From Scan"))
      .constructor<PhObject *, PhObject *>()
      .params({"workflow", "target"});

  PhType<PhBakeScanToUvCommand>("BakeScanToUvCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Calibration")
      .base_class<PhCommand>()
      .type_meta("label", std::string("Bake Scan To UV"))
      .constructor<PhObject *, PhObject *>()
      .params({"workflow", "target"});

  PhType<PhApplyProjectorCalibrationCommand>("ApplyProjectorCalibrationCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Calibration")
      .base_class<PhPlaceFromCalibratorCommand>()
      .type_meta("label", std::string("Apply Calibration"))
      .constructor<PhObject *, PhObject *>()
      .params({"workflow", "target"});

  PhType<PhPlaceCameraOnCarrierCommand>("PlaceCameraOnCarrierCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Calibration")
      .base_class<PhPlaceFromCalibratorCommand>()
      .type_meta("label", std::string("Place On Carrier"))
      .constructor<PhObject *, PhObject *>()
      .params({"workflow", "target"});

  PhType<PhPlaceCameraFromPairCommand>("PlaceCameraFromPairCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Calibration")
      .base_class<PhPlaceFromCalibratorCommand>()
      .type_meta("label", std::string("Place From Pair"))
      .constructor<PhObject *, PhObject *>()
      .params({"workflow", "target"});

  PhType<PhPlaceCameraFromGroupCommand>("PlaceCameraFromGroupCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Calibration")
      .base_class<PhPlaceFromCalibratorCommand>()
      .type_meta("label", std::string("Place From Multi-Camera"))
      .constructor<PhObject *, PhObject *>()
      .params({"workflow", "target"});

  PhType<PhPlaceScannerFromCalibratorCommand>(
      "PlaceScannerFromCalibratorCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Calibration")
      .base_class<PhPlaceFromCalibratorCommand>()
      .type_meta("label", std::string("Place From Camera"))
      .constructor<PhObject *, PhObject *>()
      .params({"workflow", "target"});
}
