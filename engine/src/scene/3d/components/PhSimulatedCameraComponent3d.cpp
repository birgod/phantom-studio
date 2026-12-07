#include "scene/3d/components/PhSimulatedCameraComponent3d.hpp"

#include "core/PhFrameStamp.hpp"
#include "core/PhImage.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/sensor/PhSensors.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPostProcessChain.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dRenderer.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace {
using Clock = std::chrono::steady_clock;
} // namespace

struct PhSimulatedCameraComponent3d::Impl {
  PhRef<PhSensorSourceResource> device;
  std::string sensor;
  float rate = 15.0f;
  float minRange = 0.1f;
  float maxRange = 10.0f;
  int frames = 0;
  Clock::time_point last;
  std::unique_ptr<PhScene3dRenderer> renderer;
  PhStatus status;

  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }
};

PhSimulatedCameraComponent3d::PhSimulatedCameraComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhSimulatedCameraComponent3d::~PhSimulatedCameraComponent3d() = default;

PhRef<PhSensorSourceResource> PhSimulatedCameraComponent3d::getDevice() const {
  return _impl->device.shared();
}

void PhSimulatedCameraComponent3d::setDevice(
    PhRef<PhSensorSourceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device = device.shared();
  notifyPropertyChanged("device");
}

const std::string &PhSimulatedCameraComponent3d::getSensor() const {
  return _impl->sensor;
}

void PhSimulatedCameraComponent3d::setSensor(const std::string &name) {
  if (_impl->sensor == name)
    return;
  _impl->sensor = name;
  notifyPropertyChanged("sensor");
}

std::string PhSimulatedCameraComponent3d::getSensorListStr() const {
  auto *device = _impl->device.get();
  return device ? device->getSensorListStr(PhCameraSensor::kKind)
                : std::string();
}

float PhSimulatedCameraComponent3d::getRate() const { return _impl->rate; }

void PhSimulatedCameraComponent3d::setRate(float hz) {
  hz = std::clamp(hz, 0.1f, 240.0f);
  if (_impl->rate == hz)
    return;
  _impl->rate = hz;
  notifyPropertyChanged("rate");
}

float PhSimulatedCameraComponent3d::getMinRange() const {
  return _impl->minRange;
}

void PhSimulatedCameraComponent3d::setMinRange(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->minRange == metres)
    return;
  _impl->minRange = metres;
  notifyPropertyChanged("minRange");
}

float PhSimulatedCameraComponent3d::getMaxRange() const {
  return _impl->maxRange;
}

void PhSimulatedCameraComponent3d::setMaxRange(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->maxRange == metres)
    return;
  _impl->maxRange = metres;
  notifyPropertyChanged("maxRange");
}

int PhSimulatedCameraComponent3d::getFrameCount() const {
  return _impl->frames;
}

PhDiagnostic PhSimulatedCameraComponent3d::getStatus() const {
  return _impl->status.get();
}

void PhSimulatedCameraComponent3d::onUnload() { _impl->renderer.reset(); }

void PhSimulatedCameraComponent3d::onUpdateContent() {
  Impl &impl = *_impl;
  auto *device = impl.device.get();
  PhNode3d *node = getNode();
  if (!device || !node)
    return impl.report(PhDiagnostic::info("Choose the simulated camera."));
  if (!device->isSimulated())
    return impl.report(PhDiagnostic::warning(
        "The device is not simulated: its frames are its own."));
  const auto sensor = device->find<PhCameraSensor>(impl.sensor);
  if (!sensor)
    return impl.report(PhDiagnostic::warning(
        "The device has no camera " +
        (impl.sensor.empty() ? std::string("sensor.") : impl.sensor + ".")));
  auto *camera = node->getComponent<PhCameraComponent3d>();
  auto *scene = dynamic_cast<PhScene3d *>(node->getScene());
  if (!camera || !scene)
    return impl.report(
        PhDiagnostic::warning("Put a Camera on this node: it films with it."));
  // Nobody reading, nothing to film.
  if (!device->isStreaming())
    return impl.report(PhDiagnostic::info("Not in use."));

  const auto now = Clock::now();
  if (impl.frames > 0 &&
      now - impl.last < std::chrono::duration<float>(1.0f / impl.rate))
    return;
  impl.last = now;

  const PhVector2i size = camera->getResolution();
  if (size.x() <= 0 || size.y() <= 0)
    return impl.report(PhDiagnostic::warning("The camera has no resolution."));
  if (!impl.renderer)
    impl.renderer = std::make_unique<PhScene3dRenderer>();
  PhScene3dRenderer &renderer = *impl.renderer;
  if (renderer.width() != size.x() || renderer.height() != size.y())
    renderer.setSize(size.x(), size.y());
  // What the camera saw at the pose the scene is in now: no frame behind.
  renderer.setPipelinedReadback(false);
  // A depth camera's depth, when the device has one to fill.
  const auto depthSensor = device->find<PhDepthSensor>();
  renderer.setDepthReadback(depthSensor != nullptr);
  renderer.postProcess().setFxaaEnabled(camera->usesFxaa());

  // ⚠️ No GPU lock here: the runtime holds PhSceneRuntime::gpuRenderMutex()
  // through the content phase, and taking it again hangs the scene.
  std::shared_ptr<PhImage> image;
  if (renderer.render(*scene, *camera))
    if (const PhImage *drawn = renderer.image(); drawn && drawn->isValid()) {
      image = std::make_shared<PhImage>(drawn->width(), drawn->height(),
                                        drawn->format());
      std::memcpy(image->data(), drawn->data(), drawn->totalBytes());
    }
  if (!image)
    return impl.report(PhDiagnostic::warning("The scene did not render."));

  // The depth, as metres within the working range; none outside it.
  std::shared_ptr<PhImage> depth;
  if (depthSensor)
    if (const PhImage *drawn = renderer.depthImage();
        drawn && drawn->isValid()) {
      depth = std::make_shared<PhImage>(drawn->width(), drawn->height(),
                                        drawn->format());
      std::memcpy(depth->data(), drawn->data(), drawn->totalBytes());
      auto *metres = reinterpret_cast<float *>(depth->data());
      const size_t count = size_t(depth->width()) * size_t(depth->height());
      for (size_t i = 0; i < count; ++i)
        if (metres[i] < impl.minRange || metres[i] > impl.maxRange)
          metres[i] = 0.0f;
    }

  PhCameraFrame frame;
  frame.stamp.hostTimeNs = PhFrameStamp::now();
  frame.image = image;
  frame.intrinsics = camera->getIntrinsics().resized(size.x(), size.y());
  if (!camera->bendsPicture())
    frame.intrinsics.distortion = PhLensDistortion::None;
  if (depth) {
    PhDepthFrame measured;
    measured.stamp = frame.stamp;
    measured.depth = std::move(depth);
    measured.color = image;
    measured.intrinsics = frame.intrinsics;
    measured.minRange = impl.minRange;
    measured.maxRange = impl.maxRange;
    depthSensor->publish(std::move(measured));
  }
  sensor->publish(std::move(frame));
  ++impl.frames;
  std::string what = std::to_string(size.x()) + "x" + std::to_string(size.y()) +
                     " at " + std::to_string(static_cast<int>(impl.rate)) +
                     " fps";
  if (depthSensor)
    what += camera->bendsPicture() ? ", no depth through a bending lens"
                                   : " with depth";
  impl.report(PhDiagnostic::ok(what));
}

PH_REGISTRATION {
  PhType<PhSimulatedCameraComponent3d>("SimulatedCameraComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Rendering")
      .type_meta(PhMeta::Unique, true)
      .type_meta(PhMeta::Description,
                 "Publishes what this node's camera sees as a simulated "
                 "camera's frames: the robot's camera in simulation.")
      .method("getSensorListStr",
              &PhSimulatedCameraComponent3d::getSensorListStr)
      .property("device", &PhSimulatedCameraComponent3d::getDevice,
                &PhSimulatedCameraComponent3d::setDevice)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The simulated camera to fill (a Simulated Camera asset). It is "
            "filmed while something reads it.")
      .property("sensor", &PhSimulatedCameraComponent3d::getSensor,
                &PhSimulatedCameraComponent3d::setSensor)
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description,
            "Which of its camera sensors; empty is the first.")
      .property("rate", &PhSimulatedCameraComponent3d::getRate,
                &PhSimulatedCameraComponent3d::setRate)
      .meta(PhMeta::Description, "Frames a second.")
      .property("minRange", &PhSimulatedCameraComponent3d::getMinRange,
                &PhSimulatedCameraComponent3d::setMinRange)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "A depth device's working range, near end: nearer is no reading.")
      .property("maxRange", &PhSimulatedCameraComponent3d::getMaxRange,
                &PhSimulatedCameraComponent3d::setMaxRange)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "A depth device's working range, far end: farther is no "
            "reading. The camera's far plane has to reach it.")
      .readonly_property("frameCount",
                         &PhSimulatedCameraComponent3d::getFrameCount)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Frames published since the scene loaded.")
      .readonly_property("status", &PhSimulatedCameraComponent3d::getStatus)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Whether it is filming, or why not.");
}
