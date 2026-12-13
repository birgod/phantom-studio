#include "scene/2d/PhScene2d.hpp"

#include "PhEngine.hpp"
#include "core/PhRef.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"
#include "scene/2d/PhComponent2d.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/PhPhysics2dBridge.hpp"
#include "scene/2d/PhScene2dArchive.hpp"
#include "scene/2d/components/PhCameraComponent2d.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhComponentCatalog.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhSceneObjectDirectory.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <unordered_map>

namespace {
const PhColor kSelectionColor(1.0f, 0.6f, 0.1f, 1.0f);
constexpr float kOutlineWidth = 1.5f;

// What is drawn, with its place in the tree: the drawing order is sorting
// order first and the tree's second.
struct Drawable {
  PhComponent2d *component;
  int order;
  size_t index;
};

// Every enabled component of every active node under `node`, in tree order.
// A node not active in hierarchy is not drawn, picked or updated, nor is
// anything under it.
void collect(PhNode2d *node, std::vector<PhComponent2d *> &out) {
  if (!node || !node->isShown())
    return;
  for (auto *component : node->getAllComponents())
    if (component && component->isEnabled())
      out.push_back(component);
  for (auto *child : node->getChildren())
    collect(child, out);
}

std::vector<Drawable> drawablesUnder(PhNode2d *root) {
  std::vector<PhComponent2d *> components;
  collect(root, components);
  std::vector<Drawable> drawables;
  drawables.reserve(components.size());
  for (size_t i = 0; i < components.size(); ++i)
    drawables.push_back({components[i], components[i]->sortingOrder(), i});
  std::ranges::stable_sort(drawables, {}, &Drawable::order);
  return drawables;
}

PhRectf worldRect(const PhMatrix4f &world, const PhRectf &local) {
  auto at = [&](float x, float y) -> PhVector2f {
    return {world(0, 0) * x + world(0, 1) * y + world(0, 3),
            world(1, 0) * x + world(1, 1) * y + world(1, 3)};
  };
  const PhVector2f lo = local.min(), hi = local.max();
  PhRectf bounds(at(lo.x(), lo.y()), PhVector2f(0.0f, 0.0f));
  bounds.expand(at(hi.x(), lo.y()));
  bounds.expand(at(hi.x(), hi.y()));
  bounds.expand(at(lo.x(), hi.y()));
  return bounds;
}
} // namespace

struct PhScene2d::Impl {
  std::unique_ptr<PhNode2d> root;
  std::unique_ptr<PhPhysics2dBridge> physics;
  std::vector<std::unique_ptr<PhNode2d>> pendingDestroy;

  int viewportWidth = 800;
  int viewportHeight = 600;
  PhVector2f viewCenter{0.0f, 0.0f};
  float viewScale = PhScene2d::kDefaultViewScale;

  // Each pointer's: the node it is over, the node it pressed, where it was.
  struct Pointer {
    PhRef<PhNode2d> over;
    PhRef<PhNode2d> pressed;
    PhVector2f at{0.0f, 0.0f};
  };
  std::unordered_map<int, Pointer> pointers;

  uint64_t renderEpoch = 0;
  uint64_t offscreenEpoch = 0;
  // What a feed is drawn into before it is resolved into its texture, one per
  // size and format in use; the feed's own texture is single-sampled.
  struct Multisampled {
    int width = 0;
    int height = 0;
    PhGpuTextureFormat format = PhGpuTextureFormat::RGBA8;
    PhGpuSampleCount samples = PhGpuSampleCount::Count1;
    std::unique_ptr<PhGpuTexture> texture;
    bool used = false;
  };
  std::vector<Multisampled> multisampled;

  PhGpuTexture *multisampledFor(int width, int height,
                                PhGpuTextureFormat format,
                                PhGpuSampleCount samples) {
    for (auto &entry : multisampled)
      if (entry.width == width && entry.height == height &&
          entry.format == format && entry.samples == samples) {
        entry.used = true;
        return entry.texture.get();
      }
    auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
    if (!gs || !gs->getDevice())
      return nullptr;
    auto texture = gs->getDevice()->newTexture();
    if (!texture)
      return nullptr;
    texture->setType(PhGpuTextureType::Texture2D);
    texture->setFormat(format);
    texture->setUsage(PhGpuTextureUsage::ColorTarget);
    texture->setSize(width, height);
    texture->setMipLevels(1);
    texture->setSampleCount(samples);
    if (!texture->create())
      return nullptr;
    multisampled.push_back(
        {width, height, format, samples, std::move(texture), true});
    return multisampled.back().texture.get();
  }
};

PhScene2d::PhScene2d()
    : PhScene(SceneType::Scene2D), _impl(std::make_unique<Impl>()) {
  _impl->root = std::make_unique<PhNode2d>("Root");
  _impl->root->setScene(this);
  _impl->physics = std::make_unique<PhPhysics2dBridge>(*this);
}

PhScene2d::~PhScene2d() {
  if (getSceneState() != SceneState::Stopped)
    stop();
  _impl->physics.reset();
  if (isLoaded())
    unload();
}

PhNode2d *PhScene2d::getRootNode() { return _impl->root.get(); }
const PhNode2d *PhScene2d::getRootNode() const { return _impl->root.get(); }

PhNode2d *PhScene2d::createNode(const std::string &name) {
  return _impl->root->createChild(name);
}

PhNode2d *
PhScene2d::createNodeWithComponent(const std::string &componentTypeName,
                                   const std::string &name) {
  return createNodeWithComponentProperties(componentTypeName, {}, name);
}

PhNode2d *PhScene2d::createNodeWithComponentProperties(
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
  if (!node->createComponentWithProperties(componentTypeName, properties)) {
    removeNodeSafe(node);
    return nullptr;
  }
  return node;
}

std::vector<std::string> PhScene2d::getComponentTypeNames() const {
  return phComponentTypeNames("Component2d");
}

std::vector<PhVariant> PhScene2d::getComponentTypeCatalog() const {
  return phComponentTypeCatalog("Component2d");
}

std::map<std::string, PhVariant>
PhScene2d::describeComponentType(const std::string &typeName) const {
  return phDescribeComponentType("Component2d", typeName);
}

std::vector<PhCameraComponent2d *> PhScene2d::getCameras() const {
  std::vector<PhComponent2d *> components;
  collect(_impl->root.get(), components);
  std::vector<PhCameraComponent2d *> cameras;
  for (auto *component : components)
    if (auto *camera = dynamic_cast<PhCameraComponent2d *>(component))
      cameras.push_back(camera);
  return cameras;
}

// --- Drawing ----------------------------------------------------------------

void PhScene2d::draw(PhGpuCommandBuffer &cb, const PhMatrix4f &viewProjection,
                     PhGpuTextureFormat colorFormat,
                     PhGpuSampleCount sampleCount, bool editor) const {
  const PhDraw2dContext context{cb, viewProjection, colorFormat, sampleCount,
                                editor};
  for (const Drawable &drawable : drawablesUnder(_impl->root.get()))
    drawable.component->draw2d(context);
}

void PhScene2d::drawGizmos(PhPrimitiveBatch &batch,
                           const PhMatrix4f &viewProjection,
                           float worldPerPixel,
                           std::span<PhNode2d *const> selected) const {
  std::vector<PhComponent2d *> components;
  collect(_impl->root.get(), components);
  auto draw = [&](bool editorTools) {
    for (auto *component : components) {
      if (component->hasFlag(PhComponentFlag::EditorOnly) != editorTools)
        continue;
      const bool isSelected =
          std::ranges::find(selected, component->getNode()) != selected.end();
      component->drawGizmo({batch, viewProjection, worldPerPixel, isSelected});
    }
  };
  // What the scene's own components show, then the selection's outlines over
  // it, then the editor's tools (the transform gizmo) over everything.
  draw(false);
  for (const PhNode2d *node : selected) {
    if (!node || !node->isActiveInHierarchy())
      continue;
    const PhMatrix4f world = node->getWorldMatrix();
    for (auto *component : node->getAllComponents()) {
      const auto local =
          component->isEnabled() ? component->localBounds() : std::nullopt;
      if (!local)
        continue;
      auto at = [&](float x, float y) -> PhVector3f {
        return {world(0, 0) * x + world(0, 1) * y + world(0, 3),
                world(1, 0) * x + world(1, 1) * y + world(1, 3), 0.0f};
      };
      const PhVector2f lo = local->min(), hi = local->max();
      const PhVector3f corners[4] = {at(lo.x(), lo.y()), at(hi.x(), lo.y()),
                                     at(hi.x(), hi.y()), at(lo.x(), hi.y())};
      batch.addPolyline(corners, 4, kOutlineWidth, kSelectionColor, true);
    }
  }
  draw(true);
}

// --- The editor's view ------------------------------------------------------

void PhScene2d::setViewportSize(int width, int height) {
  _impl->viewportWidth = std::max(width, 1);
  _impl->viewportHeight = std::max(height, 1);
}
int PhScene2d::getViewportWidth() const { return _impl->viewportWidth; }
int PhScene2d::getViewportHeight() const { return _impl->viewportHeight; }
PhVector2f PhScene2d::getViewCenter() const { return _impl->viewCenter; }
void PhScene2d::setViewCenter(const PhVector2f &center) {
  _impl->viewCenter = center;
}
float PhScene2d::getViewScale() const { return _impl->viewScale; }
void PhScene2d::setViewScale(float scale) {
  _impl->viewScale = std::clamp(scale, 1e-3f, 1e6f);
}

PhMatrix4f PhScene2d::editorViewProjection() const {
  const float halfWidth =
      static_cast<float>(_impl->viewportWidth) * 0.5f / _impl->viewScale;
  const float halfHeight =
      static_cast<float>(_impl->viewportHeight) * 0.5f / _impl->viewScale;
  PhMatrix4f m = PhMatrix4f::Identity();
  m(0, 0) = 1.0f / halfWidth;
  m(1, 1) = 1.0f / halfHeight;
  m(2, 2) = 0.0f;
  m(0, 3) = -_impl->viewCenter.x() / halfWidth;
  m(1, 3) = -_impl->viewCenter.y() / halfHeight;
  return m;
}

PhVector2f PhScene2d::viewportToWorld(float x, float y) const {
  return {_impl->viewCenter.x() +
              (x - static_cast<float>(_impl->viewportWidth) * 0.5f) /
                  _impl->viewScale,
          _impl->viewCenter.y() -
              (y - static_cast<float>(_impl->viewportHeight) * 0.5f) /
                  _impl->viewScale};
}

void PhScene2d::fitView(float coverage) {
  std::optional<PhRectf> all;
  auto include = [&](const PhRectf &rect) {
    if (!all)
      all = rect;
    else {
      all->expand(rect.min());
      all->expand(rect.max());
    }
  };
  std::function<void(PhNode2d *)> walk = [&](PhNode2d *node) {
    if (auto bounds = worldBounds(*node))
      include(*bounds);
    for (auto *child : node->getChildren())
      walk(child);
  };
  for (auto *child : _impl->root->getChildren())
    walk(child);
  for (auto *camera : getCameras()) {
    const auto res = camera->getResolution();
    include(
        PhRectf(camera->pixelToWorld({0.0f, 0.0f}), PhVector2f(0.0f, 0.0f)));
    all->expand(camera->pixelToWorld(
        {static_cast<float>(res.x()), static_cast<float>(res.y())}));
  }
  if (!all) {
    _impl->viewCenter = PhVector2f::Zero();
    _impl->viewScale = kDefaultViewScale;
    return;
  }
  if (all->width() <= 0.0f || all->height() <= 0.0f)
    return;
  _impl->viewCenter = all->center();
  _impl->viewScale =
      std::min(static_cast<float>(_impl->viewportWidth) / all->width(),
               static_cast<float>(_impl->viewportHeight) / all->height()) *
      coverage;
}

// --- Picking ----------------------------------------------------------------

std::optional<PhRectf> PhScene2d::worldBounds(const PhNode2d &node) {
  std::optional<PhRectf> bounds;
  const PhMatrix4f world = node.getWorldMatrix();
  for (auto *component : node.getAllComponents()) {
    if (!component || !component->isEnabled())
      continue;
    if (auto local = component->localBounds()) {
      const PhRectf rect = worldRect(world, *local);
      if (!bounds)
        bounds = rect;
      else {
        bounds->expand(rect.min());
        bounds->expand(rect.max());
      }
    }
  }
  return bounds;
}

PhNode2d *PhScene2d::pickNode(const PhVector2f &world,
                              uint32_t excludeFlags) const {
  const auto drawables = drawablesUnder(_impl->root.get());
  // Front-most first: the reverse of the drawing order.
  for (auto it = drawables.rbegin(); it != drawables.rend(); ++it) {
    PhNode2d *node = it->component->getNode();
    if (!node || (node->getFlags() & excludeFlags))
      continue;
    const auto local = it->component->localBounds();
    if (local && local->contains(node->worldToLocal(world)))
      return node;
  }
  return nullptr;
}

std::vector<PhNode2d *>
PhScene2d::pickNodesInRect(const PhVector2f &corner0, const PhVector2f &corner1,
                           uint32_t excludeFlags) const {
  PhRectf area(corner0, PhVector2f(0.0f, 0.0f));
  area.expand(corner1);
  std::vector<PhNode2d *> picked;
  std::function<void(PhNode2d *)> walk = [&](PhNode2d *node) {
    if (!node->isShown())
      return;
    if (!(node->getFlags() & excludeFlags))
      if (auto bounds = worldBounds(*node); bounds && bounds->intersects(area))
        picked.push_back(node);
    for (auto *child : node->getChildren())
      walk(child);
  };
  for (auto *child : _impl->root->getChildren())
    walk(child);
  return picked;
}

// --- Pictures leaving the scene --------------------------------------------

void PhScene2d::beginRenderEpoch() { ++_impl->renderEpoch; }

bool PhScene2d::claimOffscreenFrame() {
  if (_impl->renderEpoch == 0)
    return true;
  if (_impl->offscreenEpoch == _impl->renderEpoch)
    return false;
  _impl->offscreenEpoch = _impl->renderEpoch;
  return true;
}

bool PhScene2d::hasOffscreenCameras() {
  return !PhCameraFeed::forScene(getId()).empty();
}

bool PhScene2d::offscreenTargetsStale() {
  // A feed is never rebuilt -- another size is another feed -- so it is only
  // owed a frame when it never had one.
  return std::ranges::any_of(
      PhCameraFeed::forScene(getId()),
      [](const auto &feed) { return !feed->hasFrame(); });
}

void PhScene2d::renderOffscreenCameras(PhGpuCommandBuffer &commandBuffer) {
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  const PhGpuSampleCount wanted =
      gs ? gs->getMsaaSampleCount() : PhGpuSampleCount::Count1;
  for (auto &entry : _impl->multisampled)
    entry.used = false;

  for (const auto &feed : PhCameraFeed::forScene(getId())) {
    auto *camera =
        dynamic_cast<PhCameraComponent2d *>(findObjectById(feed->cameraId()));
    PhNode2d *node = camera ? camera->getNode() : nullptr;
    if (!camera || !camera->isEnabled() || !node || !node->isShown())
      continue;
    PhRenderTextureResource &texture = feed->texture();
    texture.syncTargets();
    PhGpuTexture *target = texture.getColorTarget();
    if (!target || !target->isValid())
      continue;
    const int width = static_cast<int>(target->width());
    const int height = static_cast<int>(target->height());
    const PhGpuTextureFormat format = target->format();
    PhGpuTexture *msaa =
        wanted == PhGpuSampleCount::Count1
            ? nullptr
            : _impl->multisampledFor(width, height, format, wanted);

    PhGpuColorTargetInfo color;
    if (msaa) {
      color.texture = msaa;
      color.resolveTexture = target;
    } else {
      color.texture = target;
    }
    // The camera's background: transparent, and the layers beneath a
    // composite showing it show through.
    color.clearColor = camera->getBackgroundColor();
    color.clear = true;
    color.store = true;
    if (!commandBuffer.beginRenderPass(&color, 1, nullptr))
      continue;
    commandBuffer.setViewport(
        {0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)});
    commandBuffer.setScissor({0, 0, width, height});
    // Of the feed's shape: a layer filled by the camera asks for its own.
    draw(commandBuffer,
         camera->getViewProjectionMatrix(static_cast<float>(width) /
                                         static_cast<float>(height)),
         format, msaa ? wanted : PhGpuSampleCount::Count1, false);
    commandBuffer.endRenderPass();
    texture.generateMipmaps(commandBuffer);
    feed->markFrame();
  }

  std::erase_if(_impl->multisampled,
                [](const auto &entry) { return !entry.used; });
}

std::vector<PhCameraFeedSource>
PhScene2d::feedCameras(const PhSceneObjectDirectory &directory) const {
  const std::string &sceneName = getName();
  std::vector<PhCameraFeedSource> cameras;
  for (const auto &entry : directory.objects) {
    if (entry.typeName != "CameraComponent2d")
      continue;
    auto *camera =
        dynamic_cast<PhCameraComponent2d *>(findObjectById(entry.id));
    if (!camera)
      continue;
    const auto *node = directory.findObject(entry.parentId);
    const std::string &name =
        node && !node->name.empty() ? node->name : entry.name;
    const PhVector2i resolution = camera->getResolution();
    cameras.push_back({entry.id, getId(),
                       sceneName.empty() ? name : sceneName + " / " + name,
                       entry.parentId, resolution.x(), resolution.y(),
                       /*pointable=*/true});
  }
  return cameras;
}

// --- Scene ------------------------------------------------------------------

void PhScene2d::updateContent() {
  std::vector<PhComponent2d *> components;
  collect(_impl->root.get(), components);
  for (auto *component : components)
    component->updateContent();
}

bool PhScene2d::hasLiveContent() const {
  std::vector<PhComponent2d *> components;
  collect(_impl->root.get(), components);
  return std::ranges::any_of(components,
                             [](auto *c) { return c->hasLiveContent(); });
}

bool PhScene2d::saveToFile(const std::string &path) const {
  return PhScene2dArchive::saveToFile(*this, path);
}

PhArchive PhScene2d::saveArchive() const {
  return PhScene2dArchive::saveScene(*this);
}

bool PhScene2d::loadFromFile(const std::string &path) {
  return PhScene2dArchive::loadFromFile(*this, path);
}

std::optional<PhArchive> PhScene2d::savePlayBaseline(
    std::unordered_map<std::string, PhVariant> &refs) const {
  return PhScene2dArchive::saveScene(*this, &refs);
}

void PhScene2d::restorePlayBaseline(
    const PhArchive &baseline,
    const std::unordered_map<std::string, PhVariant> &refs) {
  PhScene2dArchive::restoreScene(*this, baseline, &refs);
}

void PhScene2d::removeNodeSafe(PhNode2d *node) {
  if (!node)
    return;
  // A node with no parent is the root, which the scene keeps.
  if (auto *parent = node->getParent())
    _impl->pendingDestroy.push_back(parent->takeChild(node));
}

void PhScene2d::flushPendingDeletions() {
  std::function<void(PhNode2d *)> invalidate = [&](PhNode2d *node) {
    node->invalidateRefs();
    for (auto *c : node->getAllComponents())
      c->invalidateRefs();
    for (auto *child : node->getChildren())
      invalidate(child);
  };
  for (auto &node : _impl->pendingDestroy)
    invalidate(node.get());
  _impl->pendingDestroy.clear();
}

std::vector<PhObject *> PhScene2d::collectObjects() const {
  std::vector<PhObject *> out;
  std::function<void(PhNode2d *)> walk = [&](PhNode2d *node) {
    out.push_back(node);
    for (auto *c : node->getAllComponents())
      out.push_back(c);
    for (auto *child : node->getChildren())
      walk(child);
  };
  for (auto *child : _impl->root->getChildren())
    walk(child);
  return out;
}

void PhScene2d::onSceneLoad() { _impl->root->sceneLoad(); }
void PhScene2d::onSceneUnload() { _impl->root->sceneUnload(); }
namespace {

using PointerHook = void (PhComponent2d::*)(const PhPointerEvent2d &);

// To every enabled component of the node, each looked up again: a script
// answering may remove the others.
void tell(PhNode2d *node, PointerHook hook, const PhPointerEvent2d &event) {
  if (!node)
    return;
  std::vector<PhRef<PhComponent2d>> components;
  for (auto *c : node->getAllComponents())
    components.emplace_back(c);
  for (auto &ref : components)
    if (auto *c = ref.get(); c && c->isEnabled())
      (c->*hook)(event);
}

} // namespace

void PhScene2d::pointer(const PhScenePointer &event) {
  if (getSceneState() != SceneState::Running)
    return;
  auto &state = _impl->pointers[event.pointer];
  using Phase = PhScenePointer::Phase;

  // Where in the world: through the camera that drew the picture, cut to the
  // picture's shape as it cut it, or the editor's view.
  std::optional<PhVector2f> world;
  if (event.phase != Phase::Cancel) {
    if (event.viewPixel) {
      world = viewportToWorld(event.pixel.x(), event.pixel.y());
    } else if (auto *camera = dynamic_cast<PhCameraComponent2d *>(
                   findObjectById(event.cameraId))) {
      world = camera->pictureToWorld(event.uv, event.aspect);
    }
  }
  if (world)
    state.at = *world;
  const PhPointerEvent2d e{state.at, event.button, event.pointer, event.scroll};

  // Over what now: nothing once it left the picture.
  PhNode2d *hit = world ? pickNode(*world) : nullptr;
  if (hit != state.over.get()) {
    tell(state.over.get(), &PhComponent2d::onPointerExit, e);
    state.over = PhRef<PhNode2d>(hit);
    tell(hit, &PhComponent2d::onPointerEnter, e);
  }
  PhNode2d *pressed = state.pressed.get();
  switch (event.phase) {
  case Phase::Move:
    tell(pressed ? pressed : hit, &PhComponent2d::onPointerMove, e);
    break;
  case Phase::Press:
    state.pressed = PhRef<PhNode2d>(hit);
    tell(hit, &PhComponent2d::onPointerDown, e);
    break;
  case Phase::Release:
    // To what was pressed, wherever it is let go: a press elsewhere released
    // over a node is not its release.
    state.pressed = {};
    tell(pressed, &PhComponent2d::onPointerUp, e);
    break;
  case Phase::Scroll:
    tell(hit, &PhComponent2d::onPointerScroll, e);
    break;
  case Phase::Cancel:
    break;
  }
}

void PhScene2d::onSceneStart() {
  _impl->root->sceneStart();
  _impl->physics->start();
}
void PhScene2d::onSceneStop() {
  _impl->pointers.clear();
  _impl->physics->stop();
  _impl->root->sceneStop();
}
// Scripts first (they push the bodies), then the physics, which moves the
// nodes for what is drawn next.
void PhScene2d::onSceneUpdate(double deltaTime) {
  _impl->root->sceneUpdate(deltaTime);
  _impl->physics->update(deltaTime);
}

PhPhysics2dRayHit PhScene2d::raycast(const PhVector2f &origin,
                                     const PhVector2f &direction,
                                     float distance, uint32_t mask) const {
  return _impl->physics->raycast(origin, direction, distance, mask);
}

bool PhScene2d::isPhysicsRunning() const { return _impl->physics->isRunning(); }

bool PhScene2d::dispatchEvent(const PhEvent &event) {
  if (auto *resize = std::get_if<PhViewportResizeEvent>(&event))
    setViewportSize(static_cast<int>(resize->width),
                    static_cast<int>(resize->height));
  return _impl->root->onEvent(event);
}

void PhScene2d::onSceneEvent(const PhEvent &event) { dispatchEvent(event); }

// A new node goes to the middle of the editor's view, in its parent's frame.
void PhScene2d::placeNewNode(PhSceneNode &parent, PhSceneNode &node) const {
  auto *to = dynamic_cast<PhNode2d *>(&parent);
  auto *placed = dynamic_cast<PhNode2d *>(&node);
  if (to && placed)
    placed->setPosition(to->worldToLocal(getViewCenter()));
}

PhSceneNode *PhScene2d::getRootSceneNode() const {
  return const_cast<PhScene2d *>(this)->getRootNode();
}

PH_REGISTRATION {
  PhType<PhScene2d>("Scene2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhScene>()
      .type_meta(PhMeta::SceneKind, "2D")
      .type_meta(PhMeta::AssetIcon, "square-rotated")
      .type_meta(PhMeta::AssetColor, "#e9c46a")
      .readonly_property("rootNode",
                         [](const PhScene2d &s) {
                           return const_cast<PhNode2d *>(s.getRootNode());
                         })
      .readonly_property("componentTypeNames",
                         &PhScene2d::getComponentTypeNames)
      .readonly_property("componentTypeCatalog",
                         &PhScene2d::getComponentTypeCatalog)
      .readonly_property("cameras", &PhScene2d::getCameras)
      // Where the editor is looking: the editor's, not the scene's. Saved, a
      // pan would be an edit.
      .property("viewCenter", &PhScene2d::getViewCenter,
                &PhScene2d::setViewCenter)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .property("viewScale", &PhScene2d::getViewScale, &PhScene2d::setViewScale)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .method("getRootNode",
              static_cast<PhNode2d *(PhScene2d::*)()>(&PhScene2d::getRootNode))
      .method("createNode", &PhScene2d::createNode)
      .params({"name"})
      .defaults({"Node"})
      .method("createNodeWithComponent", &PhScene2d::createNodeWithComponent)
      .params({"componentTypeName", "name"})
      .defaults({std::string()})
      .method("createNodeWithComponentProperties",
              &PhScene2d::createNodeWithComponentProperties)
      .params({"componentTypeName", "properties", "name"})
      .defaults({std::string()})
      .method("getComponentTypeNames", &PhScene2d::getComponentTypeNames)
      .method("getComponentTypeCatalog", &PhScene2d::getComponentTypeCatalog)
      .method("describeComponentType", &PhScene2d::describeComponentType)
      .params({"typeName"})
      .method("getCameras", &PhScene2d::getCameras)
      .method("fitView", &PhScene2d::fitView)
      .params({"coverage"})
      .defaults({0.9f})
      .method("setViewportSize", &PhScene2d::setViewportSize)
      .params({"width", "height"})
      .method("raycast", &PhScene2d::raycast)
      .params({"origin", "direction", "distance", "mask"})
      .defaults({0xffffffffu})
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The nearest collider along a ray, while playing")
      .method("isPhysicsRunning", &PhScene2d::isPhysicsRunning)
      .meta(PhMeta::ReadOnly, true);
}
