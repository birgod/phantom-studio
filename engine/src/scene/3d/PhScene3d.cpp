#include "scene/3d/PhScene3d.hpp"

#include "core/PhFrameStamp.hpp"
#include "event/PhEvent.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3dArchive.hpp"
#include "scene/3d/PhScene3dImpl.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhCameraControllerComponent3d.hpp"
#include "scene/3d/components/PhLightComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/PhComponentCatalog.hpp"
#include "video/PhVideoFrame.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <vector>

// The scene itself: the node tree, its lifecycle, the events that reach it and
// what a click on it hits. What the scene is, rather than what is done with it
// -- the frame graph lives in PhScene3dRender.cpp and the physics bridge in
// PhScene3dPhysics.cpp.

namespace {} // namespace

PhScene3d::PhScene3d()
    : PhScene(SceneType::Scene3D), _impl(std::make_unique<Impl>()) {
  // A recorded plate (a rehearsal) simply runs: nothing else is there to start
  // it. A live one takes no notice.
  _impl->plate.setAutoPlay(true);
  _impl->plate.setLoop(true);
  _impl->rootNode = std::make_unique<PhNode3d>("Root");
  _impl->rootNode->setScene(this);
}

PhScene3d::~PhScene3d() {
  if (getSceneState() != SceneState::Stopped)
    stop();
  if (isLoaded())
    unload();
}

void PhScene3d::setRuntimeCamera(PhCameraComponent3d *camera) {
  if (camera) {
    auto *node = camera->getNode();
    if (!node || node->getScene() != this ||
        node->hasFlag(PhNodeFlag::EditorOnly) ||
        camera->hasFlag(PhComponentFlag::EditorOnly)) {
      return;
    }
  }
  _impl->runtimeCamera = PhRef<PhCameraComponent3d>(camera);
}
// Only while it is in this scene: a camera taken off its node (an undo command
// keeps it) or whose node left is not the scene's view any more.
PhCameraComponent3d *PhScene3d::getRuntimeCamera() {
  PhCameraComponent3d *camera = _impl->runtimeCamera.get();
  const PhNode3d *node = camera ? camera->getNode() : nullptr;
  return node && node->getScene() == this ? camera : nullptr;
}
const PhCameraComponent3d *PhScene3d::getRuntimeCamera() const {
  return const_cast<PhScene3d *>(this)->getRuntimeCamera();
}

void PhScene3d::setClearColor(const PhColor &color) {
  _impl->clearColor = color;
}
PhColor PhScene3d::getClearColor() const { return _impl->clearColor; }
void PhScene3d::setAmbientLight(const PhColor &color) {
  _impl->ambientLight = color;
}
PhColor PhScene3d::getAmbientLight() const { return _impl->ambientLight; }

PhNode3d *PhScene3d::getRootNode() { return _impl->rootNode.get(); }
const PhNode3d *PhScene3d::getRootNode() const { return _impl->rootNode.get(); }

PhNode3d *PhScene3d::createNode(const std::string &name) {
  return _impl->rootNode ? _impl->rootNode->createChild(name) : nullptr;
}

PhNode3d *
PhScene3d::createNodeWithComponent(const std::string &componentTypeName,
                                   const std::string &name) {
  return createNodeWithComponentProperties(componentTypeName, {}, name);
}

PhNode3d *PhScene3d::createNodeWithComponentProperties(
    const std::string &componentTypeName,
    const std::map<std::string, PhVariant> &properties,
    const std::string &name) {
  auto description = describeComponentType(componentTypeName);
  if (description.empty())
    return nullptr;

  std::string nodeName = name;
  if (nodeName.empty())
    nodeName = description["displayName"].toString();
  if (nodeName.empty())
    nodeName = componentTypeName;

  auto *node = createNode(nodeName);
  if (!node)
    return nullptr;
  if (!node->createComponentWithProperties(componentTypeName, properties)) {
    removeNodeSafe(node);
    return nullptr;
  }
  return node;
}

std::vector<std::string> PhScene3d::getComponentTypeNames() const {
  return phComponentTypeNames("Component3d");
}

std::vector<PhVariant> PhScene3d::getComponentTypeCatalog() const {
  return phComponentTypeCatalog("Component3d");
}

std::map<std::string, PhVariant>
PhScene3d::describeComponentType(const std::string &typeName) const {
  return phDescribeComponentType("Component3d", typeName);
}

void PhScene3d::onSceneLoad() {
  _impl->plate.setActive(true);
  _impl->stepDevice.setActive(true);
  if (_impl->rootNode)
    _impl->rootNode->sceneLoad();
}
void PhScene3d::onSceneUnload() {
  if (_impl->rootNode)
    _impl->rootNode->sceneUnload();
  _impl->plate.setActive(false);
  _impl->stepDevice.setActive(false);
  _impl->plateFrame.reset();
  _impl->plateCount = 0;
}
void PhScene3d::onSceneStart() {
  if (_impl->rootNode)
    _impl->rootNode->sceneStart();
}
void PhScene3d::onSceneStop() {
  if (_impl->rootNode)
    _impl->rootNode->sceneStop();
  _impl->overlayRenderer.invalidate();
}
void PhScene3d::onSceneUpdate(double deltaTime) {
  if (_impl->rootNode)
    _impl->rootNode->sceneUpdate(deltaTime);
}

bool PhScene3d::dispatchEvent(const PhEvent &event) {
  // Phase 1: priority handlers (e.g. gizmo) — order-independent from tree
  for (auto *h : _impl->priorityHandlers) {
    if (h && h->isEnabled() && h->onEvent(event))
      return true;
  }
  // Phase 2: normal tree traversal
  if (_impl->rootNode)
    return _impl->rootNode->onEvent(event);
  return false;
}

void PhScene3d::addPriorityEventHandler(PhComponent3d *handler) {
  if (!handler)
    return;
  auto &v = _impl->priorityHandlers;
  if (std::find(v.begin(), v.end(), handler) == v.end())
    v.push_back(handler);
}

void PhScene3d::removePriorityEventHandler(PhComponent3d *handler) {
  auto &v = _impl->priorityHandlers;
  v.erase(std::remove(v.begin(), v.end(), handler), v.end());
}

void PhScene3d::onSceneEvent(const PhEvent &event) { dispatchEvent(event); }

namespace {

bool nodeHasLiveContent(const PhNode3d *node) {
  if (!node || !node->isActiveInHierarchy())
    return false;
  for (auto *component : node->getAllComponents())
    if (component && component->isEnabled() && component->hasLiveContent())
      return true;
  for (size_t i = 0; i < node->getChildCount(); ++i)
    if (nodeHasLiveContent(node->getChild(i)))
      return true;
  return false;
}

} // namespace

bool PhScene3d::hasLiveContent() const {
  return hasPlate() || nodeHasLiveContent(getRootNode());
}

PhRef<PhResource> PhScene3d::getPlate() const {
  return _impl->plate.getSource();
}

void PhScene3d::setPlate(PhRef<PhResource> plate) {
  if (!_impl->plate.setSource(std::move(plate)))
    return;
  _impl->plateFrame.reset();
  _impl->plateCount = 0;
  notifyPropertyChanged("plate");
}

const std::string &PhScene3d::getPlateSensor() const {
  return _impl->plate.sensor();
}

void PhScene3d::setPlateSensor(const std::string &name) {
  if (_impl->plate.setSensor(name))
    notifyPropertyChanged("plateSensor");
}

std::string PhScene3d::getPlateChoices() const {
  return PhMediaPlayback::sourceChoices();
}

std::string PhScene3d::getPlateSensorChoices() const {
  return _impl->plate.sensorChoices();
}

bool PhScene3d::hasPlateDevice() const { return _impl->plate.isDeviceSource(); }

std::shared_ptr<const PhVideoFrame> PhScene3d::plateFrame() const {
  return _impl->plateFrame;
}

int64_t PhScene3d::plateTimeNs() const {
  return _impl->plateFrame ? _impl->plateFrame->captureTimeNs : 0;
}

bool PhScene3d::hasPlate() const {
  return static_cast<bool>(_impl->plate.getSource());
}

uint64_t PhScene3d::plateFrameCount() const {
  return _impl->plate.frameCount();
}

PhRef<PhSensorSourceResource> PhScene3d::getStepDevice() const {
  return _impl->stepDevice.shared();
}

void PhScene3d::setStepDevice(PhRef<PhSensorSourceResource> device) {
  std::shared_ptr<PhSensorSourceResource> held = device.shared();
  if (_impl->stepDevice.shared() == held)
    return;
  _impl->stepDevice.set(std::move(held));
  notifyPropertyChanged("stepDevice");
}

const std::string &PhScene3d::getStepSensor() const {
  return _impl->stepSensor;
}

void PhScene3d::setStepSensor(const std::string &sensor) {
  if (_impl->stepSensor == sensor)
    return;
  _impl->stepSensor = sensor;
  notifyPropertyChanged("stepSensor");
}

std::string PhScene3d::getStepSensorChoices() const {
  std::string choices;
  if (const PhSensorSourceResource *device = _impl->stepDevice.get())
    for (const std::string &name : device->getSensorNames())
      choices += (choices.empty() ? "" : "\n") + name;
  return choices;
}

bool PhScene3d::hasStepDevice() const {
  return static_cast<bool>(_impl->stepDevice);
}

bool PhScene3d::hasStepSource() const { return hasPlate() || hasStepDevice(); }

uint64_t PhScene3d::stepSourceCount() const {
  if (hasPlate())
    return plateFrameCount();
  const PhSensorSourceResource *device = _impl->stepDevice.get();
  if (!device)
    return 0;
  // Looked up each time: a device's sensors change with its settings.
  for (const auto &sensor : device->getSensors())
    if (sensor && (_impl->stepSensor.empty() ||
                   sensor->kind() + "/" + sensor->name() == _impl->stepSensor))
      return sensor->frameCount();
  return 0;
}

namespace {

// Visits exactly what nodeHasLiveContent asks. The two have to agree: an object
// that says its content is live but is never updated leaves the scene redrawing
// an unchanging picture forever, and one updated without saying so changes
// while nothing redraws.
// The content pass backwards: children last to first, then the node's
// components last to first.
void peelNodePoses(PhNode3d *node) {
  if (!node || !node->isActiveInHierarchy())
    return;
  for (size_t i = node->getChildCount(); i-- > 0;)
    peelNodePoses(node->getChild(i));
  const auto &components = node->getAllComponents();
  for (auto it = components.rbegin(); it != components.rend(); ++it)
    if (*it && (*it)->isEnabled())
      (*it)->peelPose();
}

void updateNodeContent(PhNode3d *node) {
  if (!node || !node->isActiveInHierarchy())
    return;
  for (auto *component : node->getAllComponents())
    if (component && component->isEnabled())
      component->updateContent();
  for (size_t i = 0; i < node->getChildCount(); ++i)
    updateNodeContent(node->getChild(i));
}

// After every content update, so after animation (update) and IK (content)
// have moved the joints, and before anything is drawn: skins bend their meshes,
// recorders take the pose down.
void lateUpdateNodeContent(PhNode3d *node) {
  if (!node || !node->isActiveInHierarchy())
    return;
  for (auto *component : node->getAllComponents())
    if (component && component->isEnabled())
      component->lateUpdateContent();
  for (size_t i = 0; i < node->getChildCount(); ++i)
    lateUpdateNodeContent(node->getChild(i));
}

} // namespace

void PhScene3d::updateContent() {
  // First: everything below reads the tracker at this frame's time.
  if (hasPlate()) {
    const PhVideoFrame frame = _impl->plate.acquire();
    const uint64_t count = _impl->plate.frameCount();
    if (count != _impl->plateCount && frame.isValid()) {
      auto held = std::make_shared<PhVideoFrame>(frame);
      if (held->sequence == 0)
        held->sequence = count;
      if (held->captureTimeNs == 0)
        held->captureTimeNs = PhFrameStamp::now();
      _impl->plateFrame = std::move(held);
      _impl->plateCount = count;
    }
  }
  peelNodePoses(getRootNode());
  updateNodeContent(getRootNode());
  lateUpdateNodeContent(getRootNode());
}

bool PhScene3d::saveToFile(const std::string &path) const {
  return PhScene3dArchive::saveToFile(*this, path);
}

std::optional<PhArchive> PhScene3d::savePlayBaseline(
    std::unordered_map<std::string, PhVariant> &refs) const {
  return PhScene3dArchive::saveScene(*this, &refs);
}

void PhScene3d::restorePlayBaseline(
    const PhArchive &baseline,
    const std::unordered_map<std::string, PhVariant> &refs) {
  PhScene3dArchive::restoreScene(*this, baseline, &refs);
}

PhArchive PhScene3d::saveArchive() const {
  return PhScene3dArchive::saveScene(*this);
}

bool PhScene3d::loadFromFile(const std::string &path) {
  return PhScene3dArchive::loadFromFile(*this, path);
}

namespace {

// Screen pixel -> world ray (same unprojection the gizmo uses). False for an
// empty viewport.
bool makePickContext(float screenX, float screenY,
                     const PhCameraComponent3d &camera, uint32_t viewportWidth,
                     uint32_t viewportHeight, PhPickContext &ctx) {
  const float w = static_cast<float>(viewportWidth);
  const float h = static_cast<float>(viewportHeight);
  if (w <= 0.0f || h <= 0.0f)
    return false;
  const float ndcX = 2.0f * screenX / w - 1.0f;
  const float ndcY = 1.0f - 2.0f * screenY / h;
  const PhMatrix4f invVP = camera.getViewProjectionMatrix().inverse();
  auto unproject = [&](float z) -> PhVector3f {
    auto hv = invVP * PhVector4f(ndcX, ndcY, z, 1.0f);
    const float iw = hv(3);
    return PhVector3f(hv(0) / iw, hv(1) / iw, hv(2) / iw);
  };
  ctx.cursor = {screenX, screenY};
  ctx.rayOrigin = unproject(0.0f);
  ctx.rayDirection = (unproject(1.0f) - ctx.rayOrigin).normalized();
  ctx.viewProjection = camera.getViewProjectionMatrix();
  ctx.viewportWidth = w;
  ctx.viewportHeight = h;
  return true;
}

} // namespace

PhNode3d *PhScene3d::pickNode(float screenX, float screenY,
                              const PhCameraComponent3d &camera,
                              uint32_t viewportWidth, uint32_t viewportHeight,
                              uint32_t excludeFlags) {
  PhPickContext ctx;
  if (!makePickContext(screenX, screenY, camera, viewportWidth, viewportHeight,
                       ctx))
    return nullptr;

  // Type-agnostic traversal: each component reports its own hit distance via
  // PhComponent3d::pick. The nearest world-space hit wins, so a component
  // behind another (e.g. a camera gizmo behind a model) is correctly occluded.
  PhNode3d *best = nullptr;
  float bestT = std::numeric_limits<float>::max();

  std::function<void(PhNode3d *)> walk = [&](PhNode3d *node) {
    if (!node || !node->isActiveInHierarchy())
      return;
    if ((node->getFlags() & excludeFlags) == 0) {
      for (auto *c : node->getAllComponents()) {
        if (!c || !c->isEnabled() || c == &camera)
          continue;
        const float t = c->pick(ctx);
        if (t >= 0.0f && t < bestT) {
          bestT = t;
          best = node;
        }
      }
    }
    for (size_t i = 0; i < node->getChildCount(); ++i)
      walk(node->getChild(i));
  };
  walk(getRootNode());
  return best;
}

std::vector<PhNode3d *>
PhScene3d::pickNodesInRect(const PhVector2f &corner0, const PhVector2f &corner1,
                           const PhCameraComponent3d &camera,
                           uint32_t viewportWidth, uint32_t viewportHeight,
                           uint32_t excludeFlags) {
  std::vector<PhNode3d *> hits;
  if (viewportWidth == 0 || viewportHeight == 0)
    return hits;
  PhRectPickContext ctx;
  ctx.min = {std::min(corner0.x(), corner1.x()),
             std::min(corner0.y(), corner1.y())};
  ctx.max = {std::max(corner0.x(), corner1.x()),
             std::max(corner0.y(), corner1.y())};
  ctx.viewProjection = camera.getViewProjectionMatrix();
  ctx.viewportWidth = static_cast<float>(viewportWidth);
  ctx.viewportHeight = static_cast<float>(viewportHeight);

  std::function<void(PhNode3d *)> walk = [&](PhNode3d *node) {
    if (!node || !node->isActiveInHierarchy())
      return;
    if ((node->getFlags() & excludeFlags) == 0) {
      for (auto *c : node->getAllComponents()) {
        if (c && c->isEnabled() && c != &camera && c->pickRect(ctx)) {
          hits.push_back(node);
          break;
        }
      }
    }
    for (size_t i = 0; i < node->getChildCount(); ++i)
      walk(node->getChild(i));
  };
  walk(getRootNode());
  return hits;
}

PhVector3f PhScene3d::placementPoint(float screenX, float screenY,
                                     const PhCameraComponent3d &camera,
                                     uint32_t viewportWidth,
                                     uint32_t viewportHeight,
                                     float fallbackDistance,
                                     uint32_t excludeFlags) {
  PhPickContext ctx;
  if (!makePickContext(screenX, screenY, camera, viewportWidth, viewportHeight,
                       ctx))
    return PhVector3f::Zero();

  // The nearest solid surface. Lines (grids, wire overlays) are picked with a
  // screen tolerance, so a hit on one is not a point on anything.
  float bestT = std::numeric_limits<float>::max();
  std::function<void(PhNode3d *)> walk = [&](PhNode3d *node) {
    // An excluded node takes what is under it along: a thing being placed
    // (a drop preview) must not land on itself.
    if (!node || !node->isActiveInHierarchy() ||
        (node->getFlags() & excludeFlags) != 0)
      return;
    for (auto *c : node->getAllComponents()) {
      auto *mesh = dynamic_cast<PhMeshComponent3d *>(c);
      if (!mesh || !mesh->isEnabled())
        continue;
      const auto *resource = mesh->getDrawnMesh();
      if (!resource || resource->getTopology() == PhMesh3d::Topology::Lines)
        continue;
      const float t = mesh->pick(ctx);
      if (t >= 0.0f && t < bestT)
        bestT = t;
    }
    for (size_t i = 0; i < node->getChildCount(); ++i)
      walk(node->getChild(i));
  };
  walk(getRootNode());
  if (bestT < std::numeric_limits<float>::max())
    return ctx.rayOrigin + ctx.rayDirection * bestT;

  // The ground, when the ray comes down onto it within sight.
  constexpr float kGroundReach = 1000.0f;
  if (std::abs(ctx.rayDirection.y()) > 1e-4f) {
    const float t = -ctx.rayOrigin.y() / ctx.rayDirection.y();
    if (t > 0.0f && t < kGroundReach)
      return ctx.rayOrigin + ctx.rayDirection * t;
  }
  return ctx.rayOrigin + ctx.rayDirection * std::max(fallbackDistance, 0.0f);
}

PhScene3d::RayHit PhScene3d::castRay(const PhVector3f &origin,
                                     const PhVector3f &direction,
                                     float maxDistance, const PhNode3d *skip) {
  RayHit best;
  if (direction.squaredNorm() == 0.0f || maxDistance <= 0.0f)
    return best;
  PhPickContext ctx;
  ctx.rayOrigin = origin;
  ctx.rayDirection = direction.normalized();
  float bestT = maxDistance;
  std::function<void(PhNode3d *)> walk = [&](PhNode3d *node) {
    if (!node || node == skip || !node->isActiveInHierarchy())
      return;
    for (auto *c : node->getAllComponents()) {
      auto *mesh = dynamic_cast<PhMeshComponent3d *>(c);
      if (!mesh || !mesh->isEnabled())
        continue;
      const PhMeshComponent3d::SurfaceHit hit = mesh->pickSurface(ctx);
      if (hit.t >= 0.0f && hit.t <= bestT) {
        bestT = hit.t;
        best.node = node;
        best.distance = hit.t;
        best.uv = hit.uv;
        best.normal =
            hit.normal.dot(ctx.rayDirection) > 0.0f ? -hit.normal : hit.normal;
      }
    }
    for (size_t i = 0; i < node->getChildCount(); ++i)
      walk(node->getChild(i));
  };
  walk(getRootNode());
  if (best.node)
    best.point = ctx.rayOrigin + ctx.rayDirection * best.distance;
  return best;
}

PhScene3d::MaterialSlotHit PhScene3d::pickMaterialSlot(
    float screenX, float screenY, const PhCameraComponent3d &camera,
    uint32_t viewportWidth, uint32_t viewportHeight, uint32_t excludeFlags) {
  PhPickContext ctx;
  if (!makePickContext(screenX, screenY, camera, viewportWidth, viewportHeight,
                       ctx))
    return {};

  // The nearest solid surface, whoever draws it: a surface in front hides the
  // one behind even when it has no renderer to take a material.
  MaterialSlotHit best;
  float bestT = std::numeric_limits<float>::max();
  std::function<void(PhNode3d *)> walk = [&](PhNode3d *node) {
    if (!node || !node->isActiveInHierarchy())
      return;
    if ((node->getFlags() & excludeFlags) == 0) {
      for (auto *c : node->getAllComponents()) {
        auto *mesh = dynamic_cast<PhMeshComponent3d *>(c);
        if (!mesh || !mesh->isEnabled())
          continue;
        const auto hit = mesh->pickSurface(ctx);
        if (hit.t >= 0.0f && hit.t < bestT) {
          bestT = hit.t;
          best = {node, hit.materialSlot};
        }
      }
    }
    for (size_t i = 0; i < node->getChildCount(); ++i)
      walk(node->getChild(i));
  };
  walk(getRootNode());
  if (best.node && !best.node->getComponent<PhMeshRendererComponent3d>())
    return {};
  return best;
}

void PhScene3d::removeNodeSafe(PhNode3d *node) {
  if (!node || node->isDestroyPending())
    return;
  std::lock_guard<std::mutex> lock(_impl->renderMutex);
  node->destroyLater();
  if (node->isStarted())
    node->sceneStop();
  if (node->isLoaded())
    node->sceneUnload();
  // A node with no parent is the root, which the scene keeps.
  if (auto *parent = node->getParent())
    _impl->pendingDestroyNodes.push_back(parent->takeChild(node));
}

void PhScene3d::flushPendingDeletions() {
  // References into the removed subtrees go null before any of it is
  // destroyed, so a destructor that reaches one gets nothing instead of a
  // node whose derived part is already gone (PhObject::invalidateRefs).
  std::function<void(PhNode3d *)> invalidate = [&](PhNode3d *node) {
    node->invalidateRefs();
    for (auto *c : node->getAllComponents())
      c->invalidateRefs();
    for (auto *child : node->getChildren())
      invalidate(child);
  };
  for (auto &node : _impl->pendingDestroyNodes)
    invalidate(node.get());
  _impl->pendingDestroyNodes.clear();
}

std::vector<PhObject *> PhScene3d::collectObjects() const {
  std::vector<PhObject *> out;
  std::function<void(PhNode3d *)> walk = [&](PhNode3d *node) {
    if (!node)
      return;
    out.push_back(node);
    for (auto *c : node->getAllComponents())
      out.push_back(c);
    for (auto *child : node->getChildren())
      walk(child);
  };
  for (auto *child : getRootNode()->getChildren())
    walk(child);
  return out;
}

// A new 3D node goes where the view looks: the editor camera's pivot, in its
// parent's frame. Nowhere else without a view.
void PhScene3d::placeNewNode(PhSceneNode &parent, PhSceneNode &node) const {
  auto *to = dynamic_cast<PhNode3d *>(&parent);
  auto *placed = dynamic_cast<PhNode3d *>(&node);
  auto *root = _impl->rootNode.get();
  auto *controller =
      root ? root->getComponentInChildren<PhCameraControllerComponent3d>()
           : nullptr;
  if (!to || !placed || !controller)
    return;
  const PhVector3f focus = controller->getTarget();
  const auto local = to->getWorldMatrix().inverse() *
                     PhVector4f(focus.x(), focus.y(), focus.z(), 1.0f);
  placed->transform().setPosition(PhVector3f(local(0), local(1), local(2)));
}

PhSceneNode *PhScene3d::getRootSceneNode() const {
  return const_cast<PhScene3d *>(this)->getRootNode();
}

PH_REGISTRATION {
  PhType<PhScene3d>("Scene3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhScene>()
      .type_meta(PhMeta::SceneKind, "3D")
      .type_meta(PhMeta::AssetIcon, "cube")
      .type_meta(PhMeta::AssetColor, "#569cd6")
      .readonly_property("rootNode",
                         [](const PhScene3d &s) {
                           return const_cast<PhNode3d *>(s.getRootNode());
                         })
      .readonly_property("componentTypeNames",
                         &PhScene3d::getComponentTypeNames)
      .readonly_property("componentTypeCatalog",
                         &PhScene3d::getComponentTypeCatalog)
      .readonly_property("lights", &PhScene3d::getLights)
      .method("getPlateChoices", &PhScene3d::getPlateChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("getPlateSensorChoices", &PhScene3d::getPlateSensorChoices)
      .meta(PhMeta::ReadOnly, true)
      .property("plate", &PhScene3d::getPlate, &PhScene3d::setPlate)
      .meta("options_method", "getPlateChoices")
      .meta(PhMeta::Description,
            "The live picture this scene is drawn to lie over: the camera's "
            "own video, for CG in it. The scene then takes a step for each of "
            "its frames, trackers are read at that frame's time, and a Plate "
            "layer showing a camera of this scene shows the very frame that "
            "camera's picture was drawn for.")
      .readonly_property("hasPlateDevice", &PhScene3d::hasPlateDevice)
      .meta(PhMeta::EditorVisible, false)
      .property(
          "plateSensor", [](const PhScene3d &s) { return s.getPlateSensor(); },
          [](PhScene3d &s, const std::string &v) { s.setPlateSensor(v); })
      .meta("options_method", "getPlateSensorChoices")
      .meta(PhMeta::EditorVisibleWhen, "hasPlateDevice")
      .meta(PhMeta::Description,
            "Which of the device's sensors. Empty is the first with a "
            "picture.")
      .property("stepDevice", &PhScene3d::getStepDevice,
                &PhScene3d::setStepDevice)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "A device whose sensor steps the scene: one step for each of its "
            "samples, so the picture follows a tracker sample by sample "
            "rather than beating against it. A plate steps it instead.")
      .method("getStepSensorChoices", &PhScene3d::getStepSensorChoices)
      .meta(PhMeta::ReadOnly, true)
      .readonly_property("hasStepDevice", &PhScene3d::hasStepDevice)
      .meta(PhMeta::EditorVisible, false)
      .property(
          "stepSensor", [](const PhScene3d &s) { return s.getStepSensor(); },
          [](PhScene3d &s, const std::string &v) { s.setStepSensor(v); })
      .meta("options_method", "getStepSensorChoices")
      .meta(PhMeta::EditorVisibleWhen, "hasStepDevice")
      .meta(PhMeta::Description,
            "Which of the device's sensors, as Kind/Name. Empty is its first.")
      .property(
          "clearColor", [](const PhScene3d &s) { return s.getClearColor(); },
          [](PhScene3d &s, const PhColor &v) { s.setClearColor(v); })
      .property(
          "ambientLight",
          [](const PhScene3d &s) { return s.getAmbientLight(); },
          [](PhScene3d &s, const PhColor &v) { s.setAmbientLight(v); })
      .method("getRootNode",
              static_cast<PhNode3d *(PhScene3d::*)()>(&PhScene3d::getRootNode))
      .method("createNode", &PhScene3d::createNode)
      .params({"name"})
      .defaults({"Node"})
      .method("createNodeWithComponent", &PhScene3d::createNodeWithComponent)
      .params({"componentTypeName", "name"})
      .defaults({std::string()})
      .method("createNodeWithComponentProperties",
              &PhScene3d::createNodeWithComponentProperties)
      .params({"componentTypeName", "properties", "name"})
      .defaults({std::string()})
      .method("getComponentTypeNames", &PhScene3d::getComponentTypeNames)
      .method("getComponentTypeCatalog", &PhScene3d::getComponentTypeCatalog)
      .method("describeComponentType", &PhScene3d::describeComponentType)
      .params({"typeName"})
      .method("setRuntimeCamera", &PhScene3d::setRuntimeCamera)
      .params({"camera"})
      .method("getRuntimeCamera",
              static_cast<PhCameraComponent3d *(PhScene3d::*)()>(
                  &PhScene3d::getRuntimeCamera))
      .method("getLights", &PhScene3d::getLights);
}
