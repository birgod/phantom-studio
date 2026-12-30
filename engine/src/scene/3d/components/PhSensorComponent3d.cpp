#include "scene/3d/components/PhSensorComponent3d.hpp"

#include "core/PhHash.hpp"
#include "core/PhMesh3d.hpp"
#include "device/actuator/PhActuatorGlyph.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhMeshDepth.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "resource/3d/PhLitMaterial3dResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPointCloudResource.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhSceneMeta.hpp"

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
  // In the sensor's own frame; null for a kind without points.
  std::shared_ptr<PhPointCloudResource> cloud;
  // Likewise, for a kind with a surface.
  std::shared_ptr<PhMesh3dResource> mesh;
  PhCameraIntrinsics intrinsics; // a kind with a camera model: the frustum
  float range = 0.0f;            // a kind with a beam: its length
};

} // namespace

struct PhSensorComponent3d::Impl {
  PhRef<PhSensorSourceResource> device;
  std::string sensor;

  bool showPoints = true;
  int stride = 2;
  float maxDepth = 0.0f;
  bool showFrustums = true;
  float frustumDepth = 0.3f;
  bool showActuators = true;
  float actuatorSize = 0.05f;
  PhPointCloudDraw3d::Style style;
  bool castShadows = false;

  // Rebuilt when the device or its set of sensors changes.
  std::vector<Visual> visuals;
  const PhSensorSourceResource *builtFor = nullptr; // identity only
  uint64_t builtVersion = 0;
  bool dirty = true; // a setting changed: redo the points

  PhPointCloudDraw3d draw;
  // What every surface is drawn with: lit, in the colours it was measured in.
  std::shared_ptr<PhLitMaterial3dResource> surfaceMaterial;

  // Device frame -> node: the optical convention mirrored into the node's
  // axes, then the sensor's pose on the device.
  static PhMatrix4f sensorToNode(const Visual &visual) {
    return phSensorOpticalToScene() * visual.sensor->toDevice();
  }

  void rebuild(PhSensorSourceResource *target) {
    visuals.clear();
    builtFor = target;
    builtVersion = target ? target->sensorsVersion() : 0;
    if (!target)
      return;
    for (auto &each : target->sensors()) {
      if (!sensor.empty() && each->name() != sensor)
        continue;
      Visual visual;
      visual.sensor = each;
      // Whatever kind it is: one with points gets a cloud to draw them in.
      if (each->hasPoints()) {
        visual.cloud = std::make_shared<PhPointCloudResource>();
        visual.cloud->setDynamic(true);
      }
      if (each->hasMesh())
        visual.mesh = std::make_shared<PhMesh3dResource>();
      visuals.push_back(std::move(visual));
    }
  }

  // Take the newest sample of each sensor that has one, into what is drawn of
  // it: its points, its frustum, its beam -- whichever views its kind offers
  // (PhSensor.hpp). A kind with none has nothing with a place in space.
  void refresh() {
    PhSensorViewParams params;
    params.stride = stride;
    params.maxDepth = maxDepth;
    for (auto &visual : visuals) {
      const uint64_t count = visual.sensor->frameCount();
      if (count == visual.frameCount && !dirty)
        continue;
      visual.frameCount = count;
      if (auto intrinsics = visual.sensor->latestIntrinsics())
        visual.intrinsics = *intrinsics;
      if (auto beam = visual.sensor->latestBeam())
        visual.range = *beam;
      if (visual.cloud && showPoints)
        if (auto points = visual.sensor->latestPoints(params))
          visual.cloud->setPointCloud(std::move(*points));
      if (visual.mesh && showPoints) {
        const auto surface = visual.sensor->latestMesh();
        visual.mesh->setMesh(surface ? std::make_shared<PhMesh3d>(*surface)
                                     : std::make_shared<PhMesh3d>());
      }
    }
    dirty = false;
  }
};

PhSensorComponent3d::PhSensorComponent3d() : _impl(std::make_unique<Impl>()) {}

PhSensorComponent3d::~PhSensorComponent3d() = default;

PhRef<PhSensorSourceResource> PhSensorComponent3d::device() const {
  return _impl->device.shared();
}

void PhSensorComponent3d::setDevice(PhRef<PhSensorSourceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device = device.shared();
  _impl->rebuild(_impl->device.get());
  notifyPropertyChanged("device");
}

const std::string &PhSensorComponent3d::sensor() const { return _impl->sensor; }

void PhSensorComponent3d::setSensor(const std::string &name) {
  if (_impl->sensor == name)
    return;
  _impl->sensor = name;
  _impl->rebuild(_impl->device.get());
  notifyPropertyChanged("sensor");
}

std::string PhSensorComponent3d::sensorOptions() const {
  std::string list;
  if (auto *device = _impl->device.get())
    for (const auto &sensor : device->sensors()) {
      if (!list.empty())
        list += '\n';
      list += sensor->name();
    }
  return list;
}

bool PhSensorComponent3d::showPoints() const { return _impl->showPoints; }
void PhSensorComponent3d::setShowPoints(bool show) {
  if (_impl->showPoints == show)
    return;
  _impl->showPoints = show;
  _impl->dirty = true;
  notifyPropertyChanged("showPoints");
}

int PhSensorComponent3d::stride() const { return _impl->stride; }
void PhSensorComponent3d::setStride(int stride) {
  stride = std::max(1, stride);
  if (_impl->stride == stride)
    return;
  _impl->stride = stride;
  _impl->dirty = true;
  notifyPropertyChanged("stride");
}

float PhSensorComponent3d::maxDepth() const { return _impl->maxDepth; }
void PhSensorComponent3d::setMaxDepth(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->maxDepth == metres)
    return;
  _impl->maxDepth = metres;
  _impl->dirty = true;
  notifyPropertyChanged("maxDepth");
}

float PhSensorComponent3d::pointSize() const { return _impl->style.pointSize; }
void PhSensorComponent3d::setPointSize(float size) {
  size = std::max(0.0001f, size);
  if (_impl->style.pointSize == size)
    return;
  _impl->style.pointSize = size;
  notifyPropertyChanged("pointSize");
}

#define PH_SENSOR_STYLE_VALUE(Type, Name, member, property, value)             \
  Type PhSensorComponent3d::property() const { return _impl->style.member; }   \
  void PhSensorComponent3d::set##Name(Type given) {                            \
    const Type next = value;                                                   \
    if (_impl->style.member == next)                                           \
      return;                                                                  \
    _impl->style.member = next;                                                \
    notifyPropertyChanged(#property);                                          \
  }
PH_SENSOR_STYLE_VALUE(PhPointSizeUnit, SizeUnit, sizeUnit, sizeUnit, given)
PH_SENSOR_STYLE_VALUE(PhPointShape, PointShape, shape, pointShape, given)
PH_SENSOR_STYLE_VALUE(float, EyeDome, eyeDome, eyeDome, std::max(given, 0.0f))
PH_SENSOR_STYLE_VALUE(float, EyeDomeRadius, eyeDomeRadius, eyeDomeRadius,
                      std::clamp(given, 0.5f, 8.0f))
#undef PH_SENSOR_STYLE_VALUE

bool PhSensorComponent3d::castShadows() const { return _impl->castShadows; }
void PhSensorComponent3d::setCastShadows(bool castShadows) {
  if (_impl->castShadows == castShadows)
    return;
  _impl->castShadows = castShadows;
  notifyPropertyChanged("castShadows");
}

PhPointCloudColorMode PhSensorComponent3d::colorMode() const {
  return _impl->style.colorMode;
}
void PhSensorComponent3d::setColorMode(PhPointCloudColorMode mode) {
  if (_impl->style.colorMode == mode)
    return;
  _impl->style.colorMode = mode;
  notifyPropertyChanged("colorMode");
}

PhColor PhSensorComponent3d::constantColor() const {
  return _impl->style.constantColor;
}
void PhSensorComponent3d::setConstantColor(const PhColor &color) {
  if (_impl->style.constantColor == color)
    return;
  _impl->style.constantColor = color;
  notifyPropertyChanged("constantColor");
}

bool PhSensorComponent3d::showFrustums() const { return _impl->showFrustums; }
void PhSensorComponent3d::setShowFrustums(bool show) {
  if (_impl->showFrustums == show)
    return;
  _impl->showFrustums = show;
  notifyPropertyChanged("showFrustums");
}

float PhSensorComponent3d::frustumDepth() const { return _impl->frustumDepth; }
void PhSensorComponent3d::setFrustumDepth(float metres) {
  metres = std::max(0.01f, metres);
  if (_impl->frustumDepth == metres)
    return;
  _impl->frustumDepth = metres;
  notifyPropertyChanged("frustumDepth");
}

bool PhSensorComponent3d::showActuators() const { return _impl->showActuators; }
void PhSensorComponent3d::setShowActuators(bool show) {
  if (_impl->showActuators == show)
    return;
  _impl->showActuators = show;
  notifyPropertyChanged("showActuators");
}

float PhSensorComponent3d::actuatorSize() const { return _impl->actuatorSize; }
void PhSensorComponent3d::setActuatorSize(float metres) {
  metres = std::max(0.001f, metres);
  if (_impl->actuatorSize == metres)
    return;
  _impl->actuatorSize = metres;
  notifyPropertyChanged("actuatorSize");
}

uint32_t PhSensorComponent3d::pointCount() const {
  uint32_t count = 0;
  for (const auto &visual : _impl->visuals)
    if (visual.cloud)
      count += visual.cloud->pointCount();
  return count;
}

PhSensorComponent3d::ShownPoints PhSensorComponent3d::shownPoints() const {
  for (const auto &visual : _impl->visuals)
    if (visual.cloud && visual.cloud->pointCount() > 0)
      return {visual.cloud, Impl::sensorToNode(visual)};
  return {};
}

bool PhSensorComponent3d::hasLiveContent() const {
  return _impl->device.get() != nullptr;
}

void PhSensorComponent3d::onLoad() { _impl->rebuild(_impl->device.get()); }

void PhSensorComponent3d::onUnload() {
  _impl->visuals.clear();
  _impl->builtFor = nullptr;
}

void PhSensorComponent3d::onStop() { _impl->draw.release(); }

void PhSensorComponent3d::onUpdateContent() {
  auto *device = _impl->device.get();
  if (device != _impl->builtFor ||
      (device && device->sensorsVersion() != _impl->builtVersion))
    _impl->rebuild(device);
  _impl->refresh();
}

void PhSensorComponent3d::render3d(const PhRender3dContext &context) {
  if (!_impl->showPoints || !node())
    return;
  const PhMatrix4f world = node()->worldMatrix();
  for (const auto &visual : _impl->visuals) {
    if (visual.cloud)
      _impl->draw.draw(context, *visual.cloud,
                       world * Impl::sensorToNode(visual), _impl->style);
    if (visual.mesh && context.pass == PhRender3dPass::Opaque)
      renderSurface(context, *visual.mesh, world * Impl::sensorToNode(visual));
  }
}

void PhSensorComponent3d::renderDepth3d(const PhDepthRender3dContext &context) {
  if (!_impl->showPoints || !node() || (!_impl->castShadows && !context.mark))
    return;
  const PhMatrix4f world = node()->worldMatrix();
  for (const auto &visual : _impl->visuals) {
    const PhMatrix4f model = world * Impl::sensorToNode(visual);
    if (visual.cloud)
      _impl->draw.drawDepth(context, *visual.cloud, model, _impl->style);
    if (visual.mesh)
      phDrawMeshDepth(
          context.commandBuffer, visual.mesh->view(), context.viewProjection,
          model, [](size_t) { return nullptr; }, context.time, context.forView,
          context.mark);
  }
}

uint64_t PhSensorComponent3d::depthSignature() const {
  if (!_impl->castShadows || !_impl->showPoints || !node())
    return 0;
  const PhMatrix4f world = node()->worldMatrix();
  uint64_t signature = 0;
  for (const auto &visual : _impl->visuals) {
    const PhMatrix4f model = world * Impl::sensorToNode(visual);
    if (visual.cloud)
      PhHash::combine(signature, PhPointCloudDraw3d::depthSignature(
                                     *visual.cloud, model, _impl->style));
    if (visual.mesh) {
      PhHash::combine(signature,
                      reinterpret_cast<uintptr_t>(visual.mesh.get()));
      PhHash::combine(signature, visual.mesh->version());
      PhHash::combineFloats(signature, model.data(), 16);
    }
  }
  return signature;
}

PhAABB PhSensorComponent3d::worldBounds() const {
  PhAABB bounds;
  if (!_impl->castShadows || !_impl->showPoints || !node())
    return bounds;
  const PhMatrix4f world = node()->worldMatrix();
  const auto take = [&](const PhAABB &box) {
    if (!box.isValid())
      return;
    bounds.expand(box.min);
    bounds.expand(box.max);
  };
  for (const auto &visual : _impl->visuals) {
    const PhMatrix4f model = world * Impl::sensorToNode(visual);
    if (visual.cloud)
      take(PhPointCloudDraw3d::worldBounds(*visual.cloud, model, _impl->style));
    if (visual.mesh && visual.mesh->localBounds().isValid())
      take(visual.mesh->localBounds().transformed(model));
  }
  return bounds;
}

void PhSensorComponent3d::renderSurface(const PhRender3dContext &context,
                                        const PhMesh3dResource &mesh,
                                        const PhMatrix4f &model) {
  // Held for the whole draw (see PhMesh3dResource::View).
  const PhMesh3dResource::View view = mesh.view();
  if (!view || view.mesh().indexCount() == 0)
    return;
  auto *vertices = view.vertexBuffer();
  auto *indices = view.indexBuffer();
  if (!vertices || !indices)
    return;
  if (!_impl->surfaceMaterial) {
    _impl->surfaceMaterial = std::make_shared<PhLitMaterial3dResource>();
    // Matte: a highlight would wash out the colours it was measured in.
    _impl->surfaceMaterial->setSpecular(0.0f);
  }

  PhMaterialRenderContext ctx;
  ctx.mvp = context.viewProjection * model;
  ctx.modelMatrix = model;
  ctx.viewProjection = context.viewProjection;
  ctx.cameraPosition = context.cameraPosition;
  ctx.time = context.time;
  ctx.fog = context.fog;
  ctx.lighting = context.lighting;
  ctx.shadingMode = context.shadingMode;
  ctx.topology = PhMesh3d::Topology::Triangles;
  ctx.vertexLayout = view.vertexLayout();
  ctx.sampleCount = context.sampleCount;
  ctx.mirrored = model.determinant() < 0.0f;

  PhGpuCommandBuffer &commandBuffer = context.commandBuffer;
  commandBuffer.bindVertexBuffer(0, *vertices, 0);
  commandBuffer.bindIndexBuffer(*indices, 0, false);
  if (_impl->surfaceMaterial->bind(commandBuffer, ctx))
    commandBuffer.drawIndexed(view.mesh().indexCount(), 1, 0, 0, 0);
}

void PhSensorComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  if (!node())
    return;
  const PhMatrix4f world = node()->worldMatrix();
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
    } else if (visual.range > 0.0f) {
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
  for (const auto &actuator : device->actuators()) {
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
  if (hasFlag(PhComponentFlag::EditorOnly) || !node())
    return -1.0f;
  // A ball around the device's origin: points are a view of the world, not
  // the device, and clicking the wall should not select the camera.
  const PhVector3f centre =
      transformPoint(node()->worldMatrix(), PhVector3f(0, 0, 0));
  const PhVector3f toCentre = centre - context.rayOrigin;
  const float t = toCentre.dot(context.rayDirection);
  if (t < 0.0f)
    return -1.0f;
  const float missSq = toCentre.squaredNorm() - t * t;
  return missSq <= DEVICE_PICK_RADIUS * DEVICE_PICK_RADIUS ? t : -1.0f;
}

bool PhSensorComponent3d::pickRect(const PhRectPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !node())
    return false;
  return context.withModel(node()->worldMatrix())
      .containsPoint(PhVector3f(0, 0, 0));
}

PH_REGISTRATION {
  PhType<PhSensorComponent3d>("SensorComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Sensor")
      .typeMeta(PhMeta::PresetCategory, "Sensor")
      .property("device", &PhSensorComponent3d::device,
                &PhSensorComponent3d::setDevice)
      .method("sensorOptions", &PhSensorComponent3d::sensorOptions)
      .property("sensor", &PhSensorComponent3d::sensor,
                &PhSensorComponent3d::setSensor)
      .meta(PhMeta::OptionsMethod, "sensorOptions")
      .meta(PhMeta::Description, "Show only this sensor. Empty shows all.")
      .property("showPoints", &PhSensorComponent3d::showPoints,
                &PhSensorComponent3d::setShowPoints)
      .property("stride", &PhSensorComponent3d::stride,
                &PhSensorComponent3d::setStride)
      .property("maxDepth", &PhSensorComponent3d::maxDepth,
                &PhSensorComponent3d::setMaxDepth)
      .property("pointSize", &PhSensorComponent3d::pointSize,
                &PhSensorComponent3d::setPointSize)
      .meta(PhMeta::Description,
            "How big a point is, in the size unit: pixels, or metres in the "
            "scene.")
      .property("sizeUnit", &PhSensorComponent3d::sizeUnit,
                &PhSensorComponent3d::setSizeUnit)
      .meta(PhMeta::Description,
            "Pixels stay the same at any distance; metres keep a surface of "
            "points closed as you come near.")
      .property("pointShape", &PhSensorComponent3d::pointShape,
                &PhSensorComponent3d::setPointShape)
      .meta(PhMeta::Description,
            "Square, round, or a cube point size metres a side whatever the "
            "size unit: voxel centres drawn as the voxels.")
      .property("castShadows", &PhSensorComponent3d::castShadows,
                &PhSensorComponent3d::setCastShadows)
      .meta(PhMeta::Description,
            "The points and surfaces stop light. A size in pixels is in those "
            "of the shadow map: give one in metres for a closed shadow.")
      .property("eyeDome", &PhSensorComponent3d::eyeDome,
                &PhSensorComponent3d::setEyeDome)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "Eye-dome lighting: shading from depth that shows the points' "
            "shape. Darkens edges over the whole picture while this is in "
            "view. 0 is off.")
      .property("eyeDomeRadius", &PhSensorComponent3d::eyeDomeRadius,
                &PhSensorComponent3d::setEyeDomeRadius)
      .meta(PhMeta::Min, 0.5)
      .meta(PhMeta::Max, 8.0)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Description,
            "How far round each pixel eye-dome lighting looks: wider is "
            "softer, thicker edges.")
      .property("colorMode", &PhSensorComponent3d::colorMode,
                &PhSensorComponent3d::setColorMode)
      .property("constantColor", &PhSensorComponent3d::constantColor,
                &PhSensorComponent3d::setConstantColor)
      .property("showFrustums", &PhSensorComponent3d::showFrustums,
                &PhSensorComponent3d::setShowFrustums)
      .property("frustumDepth", &PhSensorComponent3d::frustumDepth,
                &PhSensorComponent3d::setFrustumDepth)
      .property("showActuators", &PhSensorComponent3d::showActuators,
                &PhSensorComponent3d::setShowActuators)
      .property("actuatorSize", &PhSensorComponent3d::actuatorSize,
                &PhSensorComponent3d::setActuatorSize)
      .meta(PhMeta::Description,
            "How big an actuator is drawn: a servo's arc radius, in metres.")
      .readOnlyProperty("pointCount", &PhSensorComponent3d::pointCount)
      .meta(PhMeta::Transient);
}
