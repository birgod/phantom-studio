#include "PhSensorComponent3d.hpp"
#include "PhActuatorGlyph.hpp"
#include "PhNode3d.hpp"
#include "PhPointCloudResource.hpp"
#include "PhPrimitiveBatch.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhDeviceResource.hpp"
#include "PhSensorOps.hpp"
#include <algorithm>
#include <cmath>

namespace {

const PhColor SENSOR_COLOR(0.25f, 0.78f, 0.65f, 0.8f);
const PhColor SENSOR_SELECTED_COLOR(0.45f, 1.0f, 0.85f, 1.0f);
constexpr float SENSOR_GIZMO_WIDTH_PX = 1.5f;
// An actuator's travel, its command and what it measured, each its own colour
// so the gap between told and done reads at a glance.
const PhColor ACTUATOR_TRAVEL_COLOR(0.95f, 0.6f, 0.25f, 0.7f);
const PhColor ACTUATOR_TARGET_COLOR(1.0f, 0.85f, 0.2f, 1.0f);
const PhColor ACTUATOR_FEEDBACK_COLOR(0.35f, 0.9f, 0.45f, 1.0f);
constexpr float ACTUATOR_TARGET_WIDTH_PX = 2.5f;
constexpr float ACTUATOR_MARKER_PX = 7.0f;

const PhColor &actuatorColor(PhActuatorGlyph::Role role) {
  switch (role) {
  case PhActuatorGlyph::Role::Target:
    return ACTUATOR_TARGET_COLOR;
  case PhActuatorGlyph::Role::Feedback:
    return ACTUATOR_FEEDBACK_COLOR;
  case PhActuatorGlyph::Role::Travel:
    break;
  }
  return ACTUATOR_TRAVEL_COLOR;
}
// The marker at the device's origin, and what a click has to come near.
constexpr float DEVICE_MARKER_HALF_SIZE = 0.02f;
constexpr float DEVICE_PICK_RADIUS = 0.05f;

PhVector3f transformPoint(const PhMatrix4f &m, const PhVector3f &p) {
  const auto r = m * PhVector4f(p.x(), p.y(), p.z(), 1.0f);
  return PhVector3f(r(0), r(1), r(2));
}

// One sensor of the device as this component shows it.
struct Visual {
  std::shared_ptr<PhSensor> sensor;
  uint64_t frameCount = 0;
  // In the sensor's own frame; null for a sensor shown without points.
  std::shared_ptr<PhPointCloudResource> cloud;
  PhSensorIntrinsics intrinsics; // camera / depth: the frustum
  float range = 0.0f;            // range: the beam
};

} // namespace

struct PhSensorComponent3d::Impl {
  PhResourceRef<PhDeviceResource> device;
  std::string sensor;

  bool showPoints = true;
  int stride = 2;
  float maxDepth = 0.0f;
  bool showFrustums = true;
  float frustumDepth = 0.3f;
  bool showActuators = true;
  float actuatorSize = 0.05f;
  PhPointCloudDraw3d::Style style;

  // Rebuilt when the device or its set of sensors changes.
  std::vector<Visual> visuals;
  const PhDeviceResource *builtFor = nullptr; // identity only
  uint64_t builtVersion = 0;
  bool dirty = true; // a setting changed: redo the points

  PhPointCloudDraw3d draw;

  // Device frame -> node: the optical convention mirrored into the node's
  // axes, then the sensor's pose on the device.
  static PhMatrix4f sensorToNode(const Visual &visual) {
    return phSensorOpticalToScene() * visual.sensor->toDevice();
  }

  void rebuild(PhDeviceResource *target) {
    visuals.clear();
    builtFor = target;
    builtVersion = target ? target->getSensorsVersion() : 0;
    if (!target)
      return;
    for (auto &each : target->getSensors()) {
      if (!sensor.empty() && each->name() != sensor)
        continue;
      Visual visual;
      visual.sensor = each;
      if (each->type() == PhSensorType::Depth ||
          each->type() == PhSensorType::Lidar ||
          each->type() == PhSensorType::Range) {
        visual.cloud = std::make_shared<PhPointCloudResource>();
        visual.cloud->setDynamic(true);
      }
      visuals.push_back(std::move(visual));
    }
  }

  // Take the newest sample of each sensor that has one, into its points.
  void refresh() {
    for (auto &visual : visuals) {
      const uint64_t count = visual.sensor->frameCount();
      if (count == visual.frameCount && !dirty)
        continue;
      visual.frameCount = count;
      switch (visual.sensor->type()) {
      case PhSensorType::Camera:
        if (auto frame =
                phSensorCast<PhCameraSensor>(visual.sensor)->latest())
          visual.intrinsics = frame->intrinsics;
        break;
      case PhSensorType::Depth:
        if (auto frame = phSensorCast<PhDepthSensor>(visual.sensor)->latest()) {
          visual.intrinsics = frame->intrinsics;
          if (showPoints) {
            PhSensorOps::PointCloudParams params;
            params.stride = stride;
            params.maxDepth = maxDepth;
            params.axes = PhSensorAxes::Optical;
            visual.cloud->setPointCloud(
                PhSensorOps::depthToPointCloud(*frame, params));
          }
        }
        break;
      case PhSensorType::Lidar:
        if (auto frame = phSensorCast<PhLidarSensor>(visual.sensor)->latest();
            frame && showPoints)
          visual.cloud->setPointCloud(PhSensorOps::lidarToPointCloud(
              *frame, PhSensorAxes::Optical));
        break;
      case PhSensorType::Range:
        if (auto frame = phSensorCast<PhRangeSensor>(visual.sensor)->latest()) {
          visual.range = frame->range;
          PhPointCloud::Point hit;
          hit.position = PhVector3f(0.0f, 0.0f, frame->range);
          hit.intensity = frame->range;
          PhPointCloud cloud;
          if (frame->range > 0.0f)
            cloud.setPoints({hit});
          visual.cloud->setPointCloud(std::move(cloud));
        }
        break;
      case PhSensorType::Imu:
      case PhSensorType::Tag:
        break; // nothing with a place in space
      }
    }
    dirty = false;
  }
};

PhSensorComponent3d::PhSensorComponent3d() : _impl(std::make_unique<Impl>()) {}

PhSensorComponent3d::~PhSensorComponent3d() = default;

PhSharedRef<PhDeviceResource> PhSensorComponent3d::getDevice() const {
  return _impl->device.shared();
}

void PhSensorComponent3d::setDevice(
    PhSharedRef<PhDeviceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device.set(device.shared());
  _impl->rebuild(_impl->device.get());
  notifyPropertyChanged("device");
}

const std::string &PhSensorComponent3d::getSensor() const {
  return _impl->sensor;
}

void PhSensorComponent3d::setSensor(const std::string &name) {
  if (_impl->sensor == name)
    return;
  _impl->sensor = name;
  _impl->rebuild(_impl->device.get());
  notifyPropertyChanged("sensor");
}

std::string PhSensorComponent3d::getSensorListStr() const {
  std::string list;
  if (auto *device = _impl->device.get())
    for (const auto &sensor : device->getSensors()) {
      if (!list.empty())
        list += '\n';
      list += sensor->name();
    }
  return list;
}

bool PhSensorComponent3d::getShowPoints() const { return _impl->showPoints; }
void PhSensorComponent3d::setShowPoints(bool show) {
  if (_impl->showPoints == show)
    return;
  _impl->showPoints = show;
  _impl->dirty = true;
  notifyPropertyChanged("showPoints");
}

int PhSensorComponent3d::getStride() const { return _impl->stride; }
void PhSensorComponent3d::setStride(int stride) {
  stride = std::max(1, stride);
  if (_impl->stride == stride)
    return;
  _impl->stride = stride;
  _impl->dirty = true;
  notifyPropertyChanged("stride");
}

float PhSensorComponent3d::getMaxDepth() const { return _impl->maxDepth; }
void PhSensorComponent3d::setMaxDepth(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->maxDepth == metres)
    return;
  _impl->maxDepth = metres;
  _impl->dirty = true;
  notifyPropertyChanged("maxDepth");
}

float PhSensorComponent3d::getPointSize() const {
  return _impl->style.pointSize;
}
void PhSensorComponent3d::setPointSize(float pixels) {
  pixels = std::max(1.0f, pixels);
  if (_impl->style.pointSize == pixels)
    return;
  _impl->style.pointSize = pixels;
  notifyPropertyChanged("pointSize");
}

PhPointCloudColorMode PhSensorComponent3d::getColorMode() const {
  return _impl->style.colorMode;
}
void PhSensorComponent3d::setColorMode(PhPointCloudColorMode mode) {
  if (_impl->style.colorMode == mode)
    return;
  _impl->style.colorMode = mode;
  notifyPropertyChanged("colorMode");
}

PhColor PhSensorComponent3d::getConstantColor() const {
  return _impl->style.constantColor;
}
void PhSensorComponent3d::setConstantColor(const PhColor &color) {
  if (_impl->style.constantColor == color)
    return;
  _impl->style.constantColor = color;
  notifyPropertyChanged("constantColor");
}

bool PhSensorComponent3d::getShowFrustums() const {
  return _impl->showFrustums;
}
void PhSensorComponent3d::setShowFrustums(bool show) {
  if (_impl->showFrustums == show)
    return;
  _impl->showFrustums = show;
  notifyPropertyChanged("showFrustums");
}

float PhSensorComponent3d::getFrustumDepth() const {
  return _impl->frustumDepth;
}
void PhSensorComponent3d::setFrustumDepth(float metres) {
  metres = std::max(0.01f, metres);
  if (_impl->frustumDepth == metres)
    return;
  _impl->frustumDepth = metres;
  notifyPropertyChanged("frustumDepth");
}

bool PhSensorComponent3d::getShowActuators() const {
  return _impl->showActuators;
}
void PhSensorComponent3d::setShowActuators(bool show) {
  if (_impl->showActuators == show)
    return;
  _impl->showActuators = show;
  notifyPropertyChanged("showActuators");
}

float PhSensorComponent3d::getActuatorSize() const {
  return _impl->actuatorSize;
}
void PhSensorComponent3d::setActuatorSize(float metres) {
  metres = std::max(0.001f, metres);
  if (_impl->actuatorSize == metres)
    return;
  _impl->actuatorSize = metres;
  notifyPropertyChanged("actuatorSize");
}

uint32_t PhSensorComponent3d::getPointCount() const {
  uint32_t count = 0;
  for (const auto &visual : _impl->visuals)
    if (visual.cloud)
      count += visual.cloud->getPointCount();
  return count;
}

bool PhSensorComponent3d::hasLiveContent() const {
  return _impl->device.get() != nullptr;
}

void PhSensorComponent3d::onLoad() {
  _impl->device.setActive(true);
  _impl->rebuild(_impl->device.get());
}

void PhSensorComponent3d::onUnload() {
  _impl->visuals.clear();
  _impl->builtFor = nullptr;
  _impl->device.setActive(false);
}

void PhSensorComponent3d::onStop() { _impl->draw.release(); }

void PhSensorComponent3d::onUpdateContent() {
  auto *device = _impl->device.get();
  if (device != _impl->builtFor ||
      (device && device->getSensorsVersion() != _impl->builtVersion))
    _impl->rebuild(device);
  _impl->refresh();
}

void PhSensorComponent3d::render3d(const PhRender3dContext &context) {
  if (!_impl->showPoints || !getNode())
    return;
  const PhMatrix4f world = getNode()->getWorldMatrix();
  for (const auto &visual : _impl->visuals)
    if (visual.cloud)
      _impl->draw.draw(context, *visual.cloud,
                       world * Impl::sensorToNode(visual), _impl->style);
}

void PhSensorComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  if (!getNode())
    return;
  const PhMatrix4f world = getNode()->getWorldMatrix();
  const PhColor &color =
      context.selected ? SENSOR_SELECTED_COLOR : SENSOR_COLOR;

  // The device itself, so an empty or idle one is still somewhere to click.
  const float marker = DEVICE_MARKER_HALF_SIZE;
  context.batch.addWireBox(transformPoint(world, PhVector3f(0, 0, 0)),
                           PhVector3f(marker, marker, marker),
                           SENSOR_GIZMO_WIDTH_PX, color);
  if (_impl->showActuators)
    renderActuators(context, world);
  if (!_impl->showFrustums)
    return;

  for (const auto &visual : _impl->visuals) {
    const PhMatrix4f m = world * Impl::sensorToNode(visual);
    const PhVector3f origin = transformPoint(m, PhVector3f(0, 0, 0));
    if (visual.intrinsics.isValid()) {
      const auto &k = visual.intrinsics;
      const float d = _impl->frustumDepth;
      // The image's outer edges: half a pixel beyond the corner centres.
      const float l = -0.5f, t = -0.5f;
      const float r = static_cast<float>(k.width) - 0.5f;
      const float b = static_cast<float>(k.height) - 0.5f;
      const PhVector3f corners[4] = {
          transformPoint(m, k.deproject(l, t, d)),
          transformPoint(m, k.deproject(r, t, d)),
          transformPoint(m, k.deproject(r, b, d)),
          transformPoint(m, k.deproject(l, b, d)),
      };
      context.batch.addFrustum(origin, corners, SENSOR_GIZMO_WIDTH_PX, color);
    } else if (visual.sensor->type() == PhSensorType::Range &&
               visual.range > 0.0f) {
      context.batch.addLine(origin,
                            transformPoint(m, PhVector3f(0, 0, visual.range)),
                            SENSOR_GIZMO_WIDTH_PX, color);
    }
  }
}

void PhSensorComponent3d::renderActuators(const PhEditorDrawContext &context,
                                          const PhMatrix4f &world) {
  auto *device = _impl->device.get();
  if (!device)
    return;
  // Looked up each frame: an actuator's command is the thing that moves, and
  // asking it is a lock and a copy.
  for (const auto &actuator : device->getActuators()) {
    const PhMatrix4f m =
        world * phSensorOpticalToScene() * actuator->toDevice();
    const PhActuatorGlyph glyph =
        phActuatorGlyph(*actuator, _impl->actuatorSize);
    std::vector<PhVector3f> points;
    for (const auto &path : glyph.paths) {
      points.clear();
      for (const PhVector3f &p : path.points)
        points.push_back(transformPoint(m, p));
      const float width = path.role == PhActuatorGlyph::Role::Travel
                              ? SENSOR_GIZMO_WIDTH_PX
                              : ACTUATOR_TARGET_WIDTH_PX;
      context.batch.addPolyline(points.data(), points.size(), width,
                                actuatorColor(path.role), path.closed);
    }
    for (const auto &marker : glyph.markers)
      context.batch.addPoint(transformPoint(m, marker.position),
                             ACTUATOR_MARKER_PX, actuatorColor(marker.role));
    if (glyph.on) {
      const float half = _impl->actuatorSize * 0.25f;
      context.batch.addBox(transformPoint(m, PhVector3f(0, 0, 0)),
                           PhVector3f(half, half, half * 0.2f),
                           ACTUATOR_TARGET_COLOR);
    }
  }
}

float PhSensorComponent3d::pick(const PhPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !getNode())
    return -1.0f;
  // A ball around the device's origin: points are a view of the world, not
  // the device, and clicking the wall should not select the camera.
  const PhVector3f centre =
      transformPoint(getNode()->getWorldMatrix(), PhVector3f(0, 0, 0));
  const PhVector3f toCentre = centre - context.rayOrigin;
  const float t = toCentre.dot(context.rayDirection);
  if (t < 0.0f)
    return -1.0f;
  const float missSq = toCentre.squaredNorm() - t * t;
  return missSq <= DEVICE_PICK_RADIUS * DEVICE_PICK_RADIUS ? t : -1.0f;
}

bool PhSensorComponent3d::pickRect(const PhRectPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !getNode())
    return false;
  return context.withModel(getNode()->getWorldMatrix())
      .containsPoint(PhVector3f(0, 0, 0));
}

PH_REGISTRATION {
  PhType<PhSensorComponent3d>("SensorComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Sensor")
      .type_meta(PhMeta::PresetCategory, "Sensor")
      .property("device", &PhSensorComponent3d::getDevice,
                &PhSensorComponent3d::setDevice)
      .method("getSensorListStr", &PhSensorComponent3d::getSensorListStr)
      .property(
          "sensor", [](const PhSensorComponent3d &c) { return c.getSensor(); },
          [](PhSensorComponent3d &c, const std::string &v) { c.setSensor(v); })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description, "Show only this sensor. Empty shows all.")
      .property("showPoints", &PhSensorComponent3d::getShowPoints,
                &PhSensorComponent3d::setShowPoints)
      .property("stride", &PhSensorComponent3d::getStride,
                &PhSensorComponent3d::setStride)
      .property("maxDepth", &PhSensorComponent3d::getMaxDepth,
                &PhSensorComponent3d::setMaxDepth)
      .property("pointSize", &PhSensorComponent3d::getPointSize,
                &PhSensorComponent3d::setPointSize)
      .property("colorMode", &PhSensorComponent3d::getColorMode,
                &PhSensorComponent3d::setColorMode)
      .property("constantColor", &PhSensorComponent3d::getConstantColor,
                &PhSensorComponent3d::setConstantColor)
      .property("showFrustums", &PhSensorComponent3d::getShowFrustums,
                &PhSensorComponent3d::setShowFrustums)
      .property("frustumDepth", &PhSensorComponent3d::getFrustumDepth,
                &PhSensorComponent3d::setFrustumDepth)
      .property("showActuators", &PhSensorComponent3d::getShowActuators,
                &PhSensorComponent3d::setShowActuators)
      .property("actuatorSize", &PhSensorComponent3d::getActuatorSize,
                &PhSensorComponent3d::setActuatorSize)
      .meta(PhMeta::Description,
            "How big an actuator is drawn: a servo's arc radius, in metres.")
      .readonly_property("pointCount", &PhSensorComponent3d::getPointCount)
      .meta(PhMeta::Transient, true);
}
