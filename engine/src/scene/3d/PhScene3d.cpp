#include "scene/3d/PhScene3d.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhHostClock.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhStepProfile.hpp"
#include "event/PhEvent.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3dArchive.hpp"
#include "scene/3d/PhScene3dImpl.hpp"
#include "scene/3d/components/PhAudioListenerComponent3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhCameraControllerComponent3d.hpp"
#include "scene/3d/components/PhLightComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhVisibleRangeComponent3d.hpp"
#include "scene/PhComponentCatalog.hpp"
#include "scene/PhTreePasses.hpp"
#include "video/PhVideoFrame.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <unordered_set>
#include <utility>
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
  _impl->pointers.emplace(*this);
}

PhScene3d::~PhScene3d() {
  if (sceneState() != SceneState::Stopped)
    stop();
  if (isLoaded())
    unload();
}

void PhScene3d::setRuntimeCamera(PhCameraComponent3d *camera) {
  if (camera) {
    auto *node = camera->node();
    if (!node || node->scene() != this ||
        node->hasFlag(PhNodeFlag::EditorOnly) ||
        camera->hasFlag(PhComponentFlag::EditorOnly)) {
      return;
    }
  }
  _impl->runtimeCamera = PhRef<PhCameraComponent3d>(camera);
}
// Only while it is in this scene: a camera taken off its node (an undo command
// keeps it) or whose node left is not the scene's view any more.
PhCameraComponent3d *PhScene3d::runtimeCamera() {
  PhCameraComponent3d *camera = _impl->runtimeCamera.get();
  const PhNode3d *node = camera ? camera->node() : nullptr;
  return node && node->scene() == this ? camera : nullptr;
}
const PhCameraComponent3d *PhScene3d::runtimeCamera() const {
  return const_cast<PhScene3d *>(this)->runtimeCamera();
}

void PhScene3d::setClearColor(const PhColor &color) {
  _impl->clearColor = color;
}
PhColor PhScene3d::clearColor() const { return _impl->clearColor; }
void PhScene3d::setAmbientLight(const PhColor &color) {
  _impl->ambientLight = color;
}
PhColor PhScene3d::ambientLight() const { return _impl->ambientLight; }

PhNode3d *PhScene3d::rootNode() { return _impl->rootNode.get(); }
const PhNode3d *PhScene3d::rootNode() const { return _impl->rootNode.get(); }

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

std::vector<std::string> PhScene3d::componentTypeNames() const {
  return phComponentTypeNames("Component3d");
}

std::vector<PhVariant> PhScene3d::componentTypeCatalog() const {
  return phComponentTypeCatalog("Component3d");
}

std::map<std::string, PhVariant>
PhScene3d::describeComponentType(const std::string &typeName) const {
  return phDescribeComponentType("Component3d", typeName);
}

void PhScene3d::onSceneLoad() {
  _impl->plate.setActive(true);
  _impl->stepDeviceUse = PhLease(_impl->stepDevice.shared());
  if (_impl->rootNode)
    _impl->rootNode->loadNode();
}
void PhScene3d::onSceneUnload() {
  if (_impl->rootNode)
    _impl->rootNode->unloadNode();
  _impl->plate.setActive(false);
  _impl->stepDeviceUse.reset();
  _impl->plateFrame.reset();
  _impl->plateCount = 0;
}
void PhScene3d::onSceneStart() {
  if (_impl->rootNode)
    _impl->rootNode->startNode();
}
void PhScene3d::onSceneStop() {
  if (_impl->rootNode)
    _impl->rootNode->stopNode();
  _impl->pointers->clear();
  _impl->overlayRenderer.invalidate();
}

void PhScene3d::pointer(const PhScenePointer &event) {
  if (sceneState() == SceneState::Running)
    _impl->pointers->take(event);
}

void PhScene3d::setPointerView(PhCameraComponent3d *camera, float width,
                               float height) {
  _impl->pointers->setView(camera, {width, height});
}

void PhScene3d::onSceneUpdate(double deltaTime) {
  _impl->pointers->update();
  treePasses().update(*this, deltaTime);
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

bool PhScene3d::hasLiveContent() const {
  if (hasPlate())
    return true;
  const auto steps = _impl->drawList.steps(*this);
  if (std::ranges::any_of(*steps, [](const PhDrawList3d::Step &step) {
        return step.mayBeLive && step.object->hasLiveContent();
      }))
    return true;
  const auto materials = _impl->drawList.materials(*this);
  return std::ranges::any_of(materials, [](const auto &material) {
    return material->hasLiveTexture();
  });
}

PhRef<PhResource> PhScene3d::plate() const { return _impl->plate.source(); }

void PhScene3d::setPlate(PhRef<PhResource> plate) {
  if (!_impl->plate.setSource(std::move(plate)))
    return;
  _impl->plateFrame.reset();
  _impl->plateCount = 0;
  notifyPropertyChanged("plate");
}

const std::string &PhScene3d::plateSensor() const {
  return _impl->plate.sensor();
}

void PhScene3d::setPlateSensor(const std::string &name) {
  if (_impl->plate.setSensor(name))
    notifyPropertyChanged("plateSensor");
}

std::string PhScene3d::plateOptions() const {
  return PhMediaPlayback::sourceOptions();
}

std::string PhScene3d::plateSensorOptions() const {
  return _impl->plate.sensorOptions();
}

bool PhScene3d::hasPlateDevice() const { return _impl->plate.isDeviceSource(); }

std::shared_ptr<const PhVideoFrame> PhScene3d::plateFrame() const {
  return _impl->plateFrame;
}

int64_t PhScene3d::plateTimeNs() const {
  return _impl->plateFrame ? _impl->plateFrame->captureTimeNs : 0;
}

bool PhScene3d::hasPlate() const {
  return static_cast<bool>(_impl->plate.source());
}

uint64_t PhScene3d::plateFrameCount() const {
  return _impl->plate.frameCount();
}

PhRef<PhSensorSourceResource> PhScene3d::stepDevice() const {
  return _impl->stepDevice;
}

void PhScene3d::setStepDevice(PhRef<PhSensorSourceResource> device) {
  std::shared_ptr<PhSensorSourceResource> held = device.shared();
  if (_impl->stepDevice.shared() == held)
    return;
  _impl->stepDevice = held;
  if (isLoaded())
    _impl->stepDeviceUse = PhLease(std::move(held));
  notifyPropertyChanged("stepDevice");
}

const std::string &PhScene3d::stepSensor() const { return _impl->stepSensor; }

void PhScene3d::setStepSensor(const std::string &sensor) {
  if (_impl->stepSensor == sensor)
    return;
  _impl->stepSensor = sensor;
  notifyPropertyChanged("stepSensor");
}

std::string PhScene3d::stepSensorOptions() const {
  std::string choices;
  if (const PhSensorSourceResource *device = _impl->stepDevice.get())
    for (const std::string &name : device->sensorNames())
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
  for (const auto &sensor : device->sensors())
    if (sensor && (_impl->stepSensor.empty() ||
                   sensor->kind() + "/" + sensor->name() == _impl->stepSensor))
      return sensor->frameCount();
  return 0;
}

namespace {

using Step = PhDrawList3d::Step;

// Those of `node` and of what is under it that `done` has not had yet, in the
// order of a PhNode's content update, or the other way round.
template <typename Visit>
void visitLeft(PhNode3d &node, bool hasContent, bool isBackwards,
               std::unordered_set<const PhNode *> &done, const Visit &visit) {
  hasContent = hasContent && node.isEnabled() && node.isLoaded();
  const auto visitOnce = [&](const Step &step) {
    if (done.insert(step.object).second)
      visit(step);
  };
  const auto visitOn = [&](size_t i) {
    if (auto *component = node.getComponentAt(i); component->isEnabled())
      visitOnce(Step::of(*component, hasContent && component->isLoaded()));
  };
  const auto visitUnder = [&](size_t i) {
    if (PhNode3d *child = node.getChild(i); child->isShown())
      visitLeft(*child, hasContent, isBackwards, done, visit);
  };
  // Asked again each time: it may just have switched itself off, or taken some
  // of them away.
  const auto isOn = [&] { return node.isActiveInHierarchy(); };
  if (isBackwards) {
    for (size_t i = node.childCount(); i-- > 0;)
      if (i < node.childCount())
        visitUnder(i);
    for (size_t i = node.componentCount(); i-- > 0;)
      if (i < node.componentCount())
        visitOn(i);
    visitOnce(Step::of(node, hasContent));
    return;
  }
  visitOnce(Step::of(node, hasContent));
  for (size_t i = 0; i < node.componentCount() && isOn(); ++i)
    visitOn(i);
  for (size_t i = 0; i < node.childCount() && isOn(); ++i)
    visitUnder(i);
}

// `visit(step)` for each that does something as a step goes by, in document
// order or backwards.
template <typename Visit>
void eachStep(PhScene3d &scene, PhDrawList3d &list, bool isBackwards,
              const Visit &visit) {
  const auto asOf = [&] {
    return std::pair(scene.treeRevision(), scene.stateRevision());
  };
  const auto before = asOf();
  const auto steps = list.steps(scene);
  const size_t count = steps->size();
  for (size_t i = 0; i < count; ++i) {
    visit((*steps)[isBackwards ? count - 1 - i : i]);
    if (asOf() == before)
      continue;
    // Something came, went or was switched: the list may name what is no more.
    // The rest are looked for in the tree.
    std::unordered_set<const PhNode *> done;
    for (size_t had = 0; had <= i; ++had)
      done.insert((*steps)[isBackwards ? count - 1 - had : had].object);
    if (PhNode3d *root = scene.rootNode(); root && root->isActiveInHierarchy())
      visitLeft(*root, true, isBackwards, done, visit);
    return;
  }
}
} // namespace

PhAudioListenerComponent3d *PhScene3d::audioListener() const {
  for (auto *each : *_impl->roster.all<PhAudioListenerComponent3d>(*this))
    if (PhSceneWalks3d::isIn(*each, true))
      return each;
  return nullptr;
}

PhMeshBends3d &PhScene3d::meshBends() const { return _impl->meshBends; }

uint64_t PhScene3d::moves() const { return _impl->drawList.moves(*this); }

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
        held->captureTimeNs = PhHostClock::now();
      _impl->plateFrame = std::move(held);
      _impl->plateCount = count;
    }
  }
  // What was laid over the pose comes off, the top one first.
  eachStep(*this, _impl->drawList, true, [](const Step &step) {
    if (step.peelsPose)
      step.component->peelPose();
  });
  eachStep(*this, _impl->drawList, false, [](const Step &step) {
    if (!step.updatesContent)
      return;
    PhStepProfile::Work work(*step.object, PhStepWork::Content);
    step.object->onUpdateContent();
  });
  for (const auto &material : _impl->drawList.materials(*this))
    material->updateTextures();
  // After every content update, so after animation (update) and IK (content)
  // have moved the joints, and before anything is drawn: skins bend their
  // meshes, recorders take the pose down.
  eachStep(*this, _impl->drawList, false, [](const Step &step) {
    if (step.isLate)
      step.component->lateUpdateContent();
  });
  _impl->meshBends.send();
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
  const PhMatrix4f invVP = camera.viewProjectionMatrix().inverse();
  auto unproject = [&](float z) -> PhVector3f {
    auto hv = invVP * PhVector4f(ndcX, ndcY, z, 1.0f);
    const float iw = hv(3);
    return PhVector3f(hv(0) / iw, hv(1) / iw, hv(2) / iw);
  };
  ctx.cursor = {screenX, screenY};
  ctx.rayOrigin = unproject(0.0f);
  ctx.rayDirection = (unproject(1.0f) - ctx.rayOrigin).normalized();
  ctx.viewProjection = camera.viewProjectionMatrix();
  ctx.viewportWidth = w;
  ctx.viewportHeight = h;
  return true;
}

PhVector3f positionOf(const PhCameraComponent3d &camera) {
  const PhMatrix4f world = camera.viewMatrix().inverse();
  return {world(0, 3), world(1, 3), world(2, 3)};
}

// Whether `is` says so of the node or of one above it.
template <typename Is> bool isUnder(const PhNode3d *node, const Is &is) {
  for (; node; node = node->parent())
    if (is(*node))
      return true;
  return false;
}

} // namespace

std::vector<PhComponent3d *> PhScene3d::alongRay(const PhVector3f &origin,
                                                 const PhVector3f &direction,
                                                 const PhVector3f *eye,
                                                 bool onlyMeshes) const {
  return _impl->drawList.along(*this, origin, direction, eye, onlyMeshes);
}

std::vector<PhScene3d::Nearby> PhScene3d::nearby(const PhVector3f &position,
                                                 float distance,
                                                 const std::string &tag,
                                                 const PhNode3d *except) const {
  std::vector<Nearby> all;
  for (const PhDrawList3d::Nearby &each :
       _impl->drawList.nearby(*this, {.from = position,
                                      .distance = distance,
                                      .tag = tag,
                                      .except = except}))
    all.push_back({each.node, each.distance});
  return all;
}

std::vector<PhNode3d *> PhScene3d::nodesNear(const PhVector3f &position,
                                             float distance,
                                             const std::string &tag,
                                             const PhNode3d *except) const {
  std::vector<PhNode3d *> nodes;
  for (const Nearby &each : nearby(position, distance, tag, except))
    nodes.push_back(each.node);
  return nodes;
}

PhNode3d *PhScene3d::nearestNode(const PhVector3f &position, float distance,
                                 const std::string &tag,
                                 const PhNode3d *except) const {
  const auto nearest = _impl->drawList.nearby(
      *this,
      {.from = position,
       .distance =
           distance > 0.0f ? distance : std::numeric_limits<float>::infinity(),
       .tag = tag,
       .except = except,
       .onlyNearest = true});
  return nearest.empty() ? nullptr : nearest.front().node;
}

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

  const PhVector3f eye = positionOf(camera);
  for (PhComponent3d *component :
       alongRay(ctx.rayOrigin, ctx.rayDirection, &eye)) {
    PhNode3d *node = component->node();
    if ((node->flags() & excludeFlags) != 0 || component == &camera)
      continue;
    ctx.farthest = bestT;
    const float t = component->pick(ctx);
    if (t >= 0.0f && t < bestT) {
      bestT = t;
      best = node;
    }
  }
  return excludeFlags & static_cast<uint32_t>(PhNodeFlag::NotSelectable)
             ? phPickedAs(best)
             : best;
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
  ctx.viewProjection = camera.viewProjectionMatrix();
  ctx.viewportWidth = static_cast<float>(viewportWidth);
  ctx.viewportHeight = static_cast<float>(viewportHeight);

  const PhVector3f eye = positionOf(camera);
  std::function<void(PhNode3d *)> walk = [&](PhNode3d *node) {
    if (!node || !node->isActiveInHierarchy() ||
        !PhVisibleRangeComponent3d::shows(*node, eye))
      return;
    if ((node->flags() & excludeFlags) == 0) {
      for (auto *c : node->allComponents()) {
        if (c && c->isEnabled() && c != &camera && c->pickRect(ctx)) {
          PhNode3d *hit =
              excludeFlags & static_cast<uint32_t>(PhNodeFlag::NotSelectable)
                  ? phPickedAs(node)
                  : node;
          // One prefab may have many meshes.
          if (std::ranges::find(hits, hit) == hits.end())
            hits.push_back(hit);
          break;
        }
      }
    }
    for (size_t i = 0; i < node->childCount(); ++i)
      walk(node->getChild(i));
  };
  walk(rootNode());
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
  for (PhComponent3d *component :
       alongRay(ctx.rayOrigin, ctx.rayDirection, nullptr, true)) {
    const auto *mesh = dynamic_cast<const PhMeshComponent3d *>(component);
    // An excluded node takes what is under it along: a thing being placed
    // (a drop preview) must not land on itself.
    if (!mesh || isUnder(component->node(), [&](const PhNode3d &node) {
          return (node.flags() & excludeFlags) != 0;
        }))
      continue;
    ctx.farthest = bestT;
    const float t = mesh->pickSurface(ctx).t;
    if (t >= 0.0f && t < bestT)
      bestT = t;
  }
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
  for (PhComponent3d *component :
       alongRay(ctx.rayOrigin, ctx.rayDirection, nullptr, true)) {
    const auto *mesh = dynamic_cast<const PhMeshComponent3d *>(component);
    if (!mesh || (skip && isUnder(component->node(), [&](const PhNode3d &node) {
                    return &node == skip;
                  })))
      continue;
    ctx.farthest = bestT;
    const PhMeshComponent3d::SurfaceHit hit = mesh->pickSurface(ctx);
    if (hit.t >= 0.0f && hit.t <= bestT) {
      bestT = hit.t;
      best.node = component->node();
      best.distance = hit.t;
      best.uv = hit.uv;
      best.normal =
          hit.normal.dot(ctx.rayDirection) > 0.0f ? -hit.normal : hit.normal;
    }
  }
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
  const PhVector3f eye = positionOf(camera);
  for (PhComponent3d *component :
       alongRay(ctx.rayOrigin, ctx.rayDirection, &eye)) {
    const auto *mesh = dynamic_cast<const PhMeshComponent3d *>(component);
    PhNode3d *node = component->node();
    if (!mesh || (node->flags() & excludeFlags) != 0)
      continue;
    ctx.farthest = bestT;
    const auto hit = mesh->pickSurface(ctx);
    if (hit.t >= 0.0f && hit.t < bestT) {
      bestT = hit.t;
      best = {node, hit.materialSlot};
    }
  }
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
    node->stopNode();
  if (node->isLoaded())
    node->unloadNode();
  // A node with no parent is the root, which the scene keeps.
  if (auto *parent = node->parent())
    _impl->pendingDestroyNodes.push_back(parent->takeChild(node));
}

void PhScene3d::flushPendingDeletions() {
  for (auto &node : _impl->pendingDestroyNodes)
    node->invalidateTreeRefs();
  _impl->pendingDestroyNodes.clear();
}

std::vector<PhObject *> PhScene3d::collectObjects() const {
  std::vector<PhObject *> out;
  const auto walk = [&](const auto &self, PhNode3d &node) -> void {
    out.push_back(&node);
    for (size_t i = 0; i < node.componentCount(); ++i)
      out.push_back(node.getComponentAt(i));
    for (size_t i = 0; i < node.childCount(); ++i)
      self(self, *node.getChild(i));
  };
  for (size_t i = 0; i < _impl->rootNode->childCount(); ++i)
    walk(walk, *_impl->rootNode->getChild(i));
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
  const PhVector3f focus = controller->target();
  const auto local = to->worldMatrix().inverse() *
                     PhVector4f(focus.x(), focus.y(), focus.z(), 1.0f);
  placed->transform().setPosition(PhVector3f(local(0), local(1), local(2)));
}

PhSceneNode *PhScene3d::rootSceneNode() const {
  return const_cast<PhScene3d *>(this)->rootNode();
}

PH_REGISTRATION {
  PhType<PhScene3d>("Scene3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhScene>()
      .typeMeta(PhMeta::Description,
                "Nodes in 3D space: models, lights, cameras and physics.")
      .typeMeta(PhMeta::SceneKind, "3D")
      .typeMeta(PhMeta::AssetIcon, "cube")
      .typeMeta(PhMeta::AssetColor, "#569cd6")
      .readOnlyProperty("rootNode",
                        [](const PhScene3d &s) {
                          return const_cast<PhNode3d *>(s.rootNode());
                        })
      .readOnlyProperty("componentTypeNames", &PhScene3d::componentTypeNames)
      .readOnlyProperty("componentTypeCatalog",
                        &PhScene3d::componentTypeCatalog)
      .readOnlyProperty("lights", &PhScene3d::lights)
      .method("plateOptions", &PhScene3d::plateOptions)
      .meta(PhMeta::ReadOnly)
      .method("plateSensorOptions", &PhScene3d::plateSensorOptions)
      .meta(PhMeta::ReadOnly)
      .property("plate", &PhScene3d::plate, &PhScene3d::setPlate)
      .meta(PhMeta::OptionsMethod, "plateOptions")
      .meta(PhMeta::Description,
            "The live picture this scene is drawn to lie over: the camera's "
            "own video, for CG in it. The scene then takes a step for each of "
            "its frames, trackers are read at that frame's time, and a Plate "
            "layer showing a camera of this scene shows the very frame that "
            "camera's picture was drawn for.")
      .readOnlyProperty("hasPlateDevice", &PhScene3d::hasPlateDevice)
      .meta(PhMeta::EditorVisible, false)
      .property("plateSensor", &PhScene3d::plateSensor,
                &PhScene3d::setPlateSensor)
      .meta(PhMeta::OptionsMethod, "plateSensorOptions")
      .meta(PhMeta::EditorVisibleWhen, "hasPlateDevice")
      .meta(PhMeta::Description,
            "Which of the device's sensors. Empty is the first with a "
            "picture.")
      .property("stepDevice", &PhScene3d::stepDevice, &PhScene3d::setStepDevice)
      .meta(PhMeta::NoLease)
      .meta(PhMeta::Description,
            "A device whose sensor steps the scene: one step for each of its "
            "samples, so the picture follows a tracker sample by sample "
            "rather than beating against it. A plate steps it instead.")
      .method("stepSensorOptions", &PhScene3d::stepSensorOptions)
      .meta(PhMeta::ReadOnly)
      .readOnlyProperty("hasStepDevice", &PhScene3d::hasStepDevice)
      .meta(PhMeta::EditorVisible, false)
      .property("stepSensor", &PhScene3d::stepSensor, &PhScene3d::setStepSensor)
      .meta(PhMeta::OptionsMethod, "stepSensorOptions")
      .meta(PhMeta::EditorVisibleWhen, "hasStepDevice")
      .meta(PhMeta::Description,
            "Which of the device's sensors, as Kind/Name. Empty is its first.")
      .property("clearColor", &PhScene3d::clearColor, &PhScene3d::setClearColor)
      .property("ambientLight", &PhScene3d::ambientLight,
                &PhScene3d::setAmbientLight)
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
      .method("describeComponentType", &PhScene3d::describeComponentType)
      .params({"typeName"})
      .method("nodesNear", &PhScene3d::nodesNear)
      .params({"position", "distance", "tag", "except"})
      .defaults({std::string(), static_cast<PhNode3d *>(nullptr)})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The nodes within a distance of a place, in metres, nearest first: "
            "by the box round what is on each, or by its origin when it has "
            "nothing. With a tag, those that have it, each with all that is "
            "under it. Except leaves out a node and what it is a part of: the "
            "one that looks about.")
      .method("nearestNode", &PhScene3d::nearestNode)
      .params({"position", "distance", "tag", "except"})
      .defaults({0.0f, std::string(), static_cast<PhNode3d *>(nullptr)})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The nearest of the nodes that nodesNear finds, or null; with a "
            "distance of 0 however far it is.")
      .method("setRuntimeCamera", &PhScene3d::setRuntimeCamera)
      .params({"camera"})
      .method<PhCameraComponent3d *()>("runtimeCamera",
                                       &PhScene3d::runtimeCamera);
}
