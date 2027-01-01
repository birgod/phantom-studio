#include "scene/2d/PhScene2d.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "core/PhRef.hpp"
#include "core/PhStepProfile.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPictureMix.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "render/PhSpriteBatch2d.hpp"
#include "render/PhTexturePool.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"
#include "scene/2d/PhComponent2d.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/PhPhysics2dBridge.hpp"
#include "scene/2d/PhScene2dArchive.hpp"
#include "scene/2d/components/PhCameraComponent2d.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhComponentCatalog.hpp"
#include "scene/PhPointerBoard.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "scene/PhTreePasses.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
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
  for (auto *component : node->allComponents())
    if (component && component->isEnabled())
      out.push_back(component);
  for (auto *child : node->children())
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
  std::optional<float> fitCoverage; // none once it is moved
  PhVector2f fittedSize{0.0f, 0.0f};

  // Each pointer's: the node it is over, the node it pressed, where it was.
  struct Pointer {
    PhRef<PhNode2d> over;
    PhRef<PhNode2d> pressed;
    PhVector2f at{0.0f, 0.0f};
    PhVector2f pressedAt{0.0f, 0.0f};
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
  // What is being drawn; kept for its buffer.
  PhSpriteBatch2d sprites;

  PhGpuTexture *multisampledFor(int width, int height,
                                PhGpuTextureFormat format,
                                PhGpuSampleCount samples) {
    for (auto &entry : multisampled)
      if (entry.width == width && entry.height == height &&
          entry.format == format && entry.samples == samples) {
        entry.used = true;
        return entry.texture.get();
      }
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!gs || !gs->device())
      return nullptr;
    auto texture = gs->device()->newTexture();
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
  if (sceneState() != SceneState::Stopped)
    stop();
  _impl->physics.reset();
  if (isLoaded())
    unload();
}

PhNode2d *PhScene2d::rootNode() { return _impl->root.get(); }
const PhNode2d *PhScene2d::rootNode() const { return _impl->root.get(); }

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

std::vector<std::string> PhScene2d::componentTypeNames() const {
  return phComponentTypeNames("Component2d");
}

std::vector<PhVariant> PhScene2d::componentTypeCatalog() const {
  return phComponentTypeCatalog("Component2d");
}

std::map<std::string, PhVariant>
PhScene2d::describeComponentType(const std::string &typeName) const {
  return phDescribeComponentType("Component2d", typeName);
}

std::vector<PhCameraComponent2d *> PhScene2d::cameras() const {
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
  PhSpriteBatch2d &sprites = _impl->sprites;
  sprites.clear();
  const PhDraw2dContext context{sprites, viewProjection, colorFormat,
                                sampleCount, editor};
  for (const Drawable &drawable : drawablesUnder(_impl->root.get())) {
    PhStepProfile::Work work(*drawable.component, PhStepWork::Drawing);
    drawable.component->draw2d(context);
  }
  if (sprites.upload())
    sprites.draw(cb, 0, sprites.size(), colorFormat, sampleCount);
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
          std::ranges::find(selected, component->node()) != selected.end();
      component->drawGizmo({batch, viewProjection, worldPerPixel, isSelected});
    }
  };
  // What the scene's own components show, then the selection's outlines over
  // it, then the editor's tools (the transform gizmo) over everything.
  draw(false);
  for (const PhNode2d *node : selected) {
    if (!node || !node->isActiveInHierarchy())
      continue;
    const PhMatrix4f world = node->worldMatrix();
    for (auto *component : node->allComponents()) {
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
int PhScene2d::viewportWidth() const { return _impl->viewportWidth; }
int PhScene2d::viewportHeight() const { return _impl->viewportHeight; }
PhVector2f PhScene2d::viewCenter() const { return _impl->viewCenter; }
void PhScene2d::setViewCenter(const PhVector2f &center) {
  _impl->viewCenter = center;
  _impl->fitCoverage.reset();
}
float PhScene2d::viewScale() const { return _impl->viewScale; }
void PhScene2d::setViewScale(float scale) {
  _impl->viewScale = std::clamp(scale, 1e-3f, 1e6f);
  _impl->fitCoverage.reset();
}
bool PhScene2d::isViewFitted() const { return _impl->fitCoverage.has_value(); }

PhVector2f PhScene2d::fittedSize() const {
  return isViewFitted() ? _impl->fittedSize : PhVector2f(0.0f, 0.0f);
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
    for (auto *child : node->children())
      walk(child);
  };
  for (auto *child : _impl->root->children())
    walk(child);
  for (auto *camera : cameras()) {
    const auto res = camera->resolution();
    include(
        PhRectf(camera->pixelToWorld({0.0f, 0.0f}), PhVector2f(0.0f, 0.0f)));
    all->expand(camera->pixelToWorld(
        {static_cast<float>(res.x()), static_cast<float>(res.y())}));
  }
  if (!all) {
    _impl->viewCenter = PhVector2f::Zero();
    _impl->viewScale = kDefaultViewScale;
    _impl->fitCoverage.reset();
    return;
  }
  _impl->fitCoverage = coverage;
  _impl->fittedSize = {all->width() / coverage, all->height() / coverage};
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
  const PhMatrix4f world = node.worldMatrix();
  for (auto *component : node.allComponents()) {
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
    PhNode2d *node = it->component->node();
    if (!node || (node->flags() & excludeFlags))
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
    if (!(node->flags() & excludeFlags))
      if (auto bounds = worldBounds(*node); bounds && bounds->intersects(area))
        picked.push_back(node);
    for (auto *child : node->children())
      walk(child);
  };
  for (auto *child : _impl->root->children())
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
  return !PhCameraFeed::forScene(id()).empty();
}

bool PhScene2d::offscreenTargetsStale() {
  // A feed is never rebuilt -- another size is another feed -- so it is only
  // owed a frame when it never had one.
  return std::ranges::any_of(
      PhCameraFeed::forScene(id()),
      [](const auto &feed) { return !feed->hasFrame(); });
}

void PhScene2d::renderOffscreenCameras(PhGpuCommandBuffer &commandBuffer) {
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  const PhGpuSampleCount wanted =
      gs ? gs->msaaSampleCount() : PhGpuSampleCount::Count1;
  for (auto &entry : _impl->multisampled)
    entry.used = false;

  for (const auto &feed : PhCameraFeed::forScene(id())) {
    auto *camera =
        dynamic_cast<PhCameraComponent2d *>(findObjectById(feed->cameraId()));
    PhNode2d *node = camera ? camera->node() : nullptr;
    if (!camera || !camera->isEnabled() || !node || !node->isShown())
      continue;
    PhRenderTextureResource &texture = feed->texture();
    texture.syncTargets();
    PhGpuTexture *target = texture.colorTarget();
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
    color.clearColor = camera->backgroundColor();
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

std::vector<std::string> PhScene2d::coverNames() const {
  std::vector<std::string> names;
  for (const Drawable &drawable : drawablesUnder(_impl->root.get()))
    if (const std::string &name = drawable.component->node()->name();
        drawable.component->localBounds() &&
        std::ranges::find(names, name) == names.end())
      names.push_back(name);
  return names;
}

bool PhScene2d::renderCovers(PhGpuCommandBuffer &cb,
                             const PhCameraComponent2d &camera, size_t first,
                             PhGpuTexture &into) const {
  using Paint = PhPictureMix::Paint;
  constexpr Paint kPaints[] = {Paint::Red, Paint::Green, Paint::Blue};
  std::unordered_map<std::string, Paint> paints;
  const std::vector<std::string> names = coverNames();
  for (size_t i = first; i < names.size() && i - first < std::size(kPaints);
       ++i)
    paints.emplace(names[i], kPaints[i - first]);

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  const PhGpuSampleCount samples =
      gs ? gs->msaaSampleCount() : PhGpuSampleCount::Count1;
  const auto width = static_cast<float>(into.width());
  const auto height = static_cast<float>(into.height());
  const PhMatrix4f viewProjection =
      camera.getViewProjectionMatrix(width / height);
  const auto pass = [&](const PhGpuColorTargetInfo &color, const auto &draw) {
    if (!cb.beginRenderPass(&color, 1, nullptr))
      return false;
    cb.setViewport({0.0f, 0.0f, width, height});
    cb.setScissor({0, 0, static_cast<int>(into.width()),
                   static_cast<int>(into.height())});
    draw();
    cb.endRenderPass();
    return true;
  };

  // Neighbours in one paint are drawn at once, and painted over then.
  const std::vector<Drawable> drawables = drawablesUnder(_impl->root.get());
  const auto paintOf = [&](const Drawable &drawable) {
    const auto found = paints.find(drawable.component->node()->name());
    return found == paints.end() ? Paint::Black : found->second;
  };
  PhSpriteBatch2d &sprites = _impl->sprites;
  sprites.clear();
  const PhDraw2dContext context{sprites, viewProjection,
                                PhGpuTextureFormat::RGBA8, samples, false};
  std::vector<size_t> ends; // of what each draws
  ends.reserve(drawables.size());
  for (const Drawable &drawable : drawables) {
    drawable.component->draw2d(context);
    ends.push_back(sprites.size());
  }
  if (!sprites.upload())
    return false;
  size_t drawn = 0;
  PhGpuColorTargetInfo target;
  target.texture = &into;
  target.clear = true;
  target.clearColor = into.clearColor();
  for (size_t next = 0; next < drawables.size();) {
    const auto picture =
        PhTexturePool::take(into.width(), into.height(), context.colorFormat);
    const auto edges = samples == PhGpuSampleCount::Count1
                           ? nullptr
                           : PhTexturePool::take(into.width(), into.height(),
                                                 context.colorFormat, samples);
    if (!picture || (!edges && samples != PhGpuSampleCount::Count1))
      return false;
    PhGpuColorTargetInfo color;
    color.texture = edges ? edges.get() : picture.get();
    color.resolveTexture = edges ? picture.get() : nullptr;
    color.clear = true;
    color.clearColor = picture->clearColor();
    const Paint paint = paintOf(drawables[next]);
    while (next < drawables.size() && paintOf(drawables[next]) == paint)
      ++next;
    const size_t end = ends[next - 1];
    if (!pass(color, [&] {
          sprites.draw(cb, drawn, end, context.colorFormat, samples);
        }))
      return false;
    drawn = end;
    PhPictureMix::Mix mix;
    mix.picture = picture.get();
    mix.paint = paint;
    if (!pass(target, [&] {
          PhPictureMix::draw(cb, mix, into.format(), PhGpuSampleCount::Count1);
        }))
      return false;
    target.clear = false;
  }
  return !target.clear || pass(target, [] {});
}

std::vector<PhCameraFeedSource>
PhScene2d::feedCameras(const PhSceneObjectDirectory &directory) const {
  const std::string &sceneName = name();
  std::vector<PhCameraFeedSource> cameras;
  for (const auto *said : directory.objectsOf("CameraComponent2d")) {
    const PhSceneObjectDirectoryEntry &entry = *said;
    auto *camera =
        dynamic_cast<PhCameraComponent2d *>(findObjectById(entry.id));
    if (!camera)
      continue;
    const auto *node = directory.findObject(entry.parentId);
    const std::string &name =
        node && !node->name.empty() ? node->name : entry.name;
    const PhVector2i resolution = camera->resolution();
    cameras.push_back({entry.id, id(),
                       sceneName.empty() ? name : sceneName + " / " + name,
                       entry.parentId, resolution.x(), resolution.y(),
                       /*pointable=*/true});
  }
  return cameras;
}

// --- Scene ------------------------------------------------------------------

void PhScene2d::updateContent() { treePasses().updateContent(*this); }

bool PhScene2d::hasLiveContent() const {
  return treePasses().hasLiveContent(*this);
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
  if (auto *parent = node->parent())
    _impl->pendingDestroy.push_back(parent->takeChild(node));
}

void PhScene2d::flushPendingDeletions() {
  for (auto &node : _impl->pendingDestroy)
    node->invalidateTreeRefs();
  _impl->pendingDestroy.clear();
}

std::vector<PhObject *> PhScene2d::collectObjects() const {
  std::vector<PhObject *> out;
  std::function<void(PhNode2d *)> walk = [&](PhNode2d *node) {
    out.push_back(node);
    for (auto *c : node->allComponents())
      out.push_back(c);
    for (auto *child : node->children())
      walk(child);
  };
  for (auto *child : _impl->root->children())
    walk(child);
  return out;
}

void PhScene2d::onSceneLoad() { _impl->root->loadNode(); }
void PhScene2d::onSceneUnload() { _impl->root->unloadNode(); }
namespace {

using PointerHook = void (PhComponent2d::*)(const PhPointerEvent2d &);

// To every enabled component of the node, each looked up again: a script
// answering may remove the others.
void tell(PhNode2d *node, PointerHook hook, const PhPointerEvent2d &event) {
  if (!node)
    return;
  std::vector<PhRef<PhComponent2d>> components;
  for (auto *c : node->allComponents())
    components.emplace_back(c);
  for (auto &ref : components)
    if (auto *c = ref.get(); c && c->isEnabled())
      (c->*hook)(event);
}

// The node and those it is in, innermost first.
std::vector<std::string> chainOf(const PhNode2d *node) {
  std::vector<std::string> ids;
  for (; node; node = node->parent())
    ids.push_back(node->id());
  return ids;
}

} // namespace

void PhScene2d::pointer(const PhScenePointer &event) {
  if (sceneState() != SceneState::Running)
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
  if (event.phase == Phase::Press)
    state.pressedAt = state.at;
  if (PhPointerBoard::isWatched()) {
    const PhNode2d *holds = pressed;
    if (event.phase == Phase::Press)
      holds = hit;
    else if (event.phase == Phase::Release || event.phase == Phase::Cancel)
      holds = nullptr;
    PhPointerReport report;
    report.pointer = event.pointer;
    report.over = chainOf(hit);
    report.held = chainOf(holds);
    report.position = {state.at.x(), state.at.y(), 0.0f};
    report.grabbed = report.position;
    report.pressedAt = {state.pressedAt.x(), state.pressedAt.y(), 0.0f};
    if (event.phase == Phase::Scroll)
      report.scroll = event.scroll.y();
    PhPointerBoard::report(report);
  }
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
    // Taken away while it held something: it lets go of that.
    state.pressed = {};
    tell(pressed, &PhComponent2d::onPointerUp, e);
    break;
  }
}

void PhScene2d::onSceneStart() {
  _impl->root->startNode();
  _impl->physics->start();
}
void PhScene2d::onSceneStop() {
  // Over nothing any more.
  if (PhPointerBoard::isWatched())
    for (const auto &[id, pointer] : _impl->pointers) {
      PhPointerReport report;
      report.pointer = id;
      PhPointerBoard::report(report);
    }
  _impl->pointers.clear();
  _impl->physics->stop();
  _impl->root->stopNode();
}
// Scripts first (they push the bodies), then the physics, which moves the
// nodes for what is drawn next.
void PhScene2d::onSceneUpdate(double deltaTime) {
  treePasses().update(*this, deltaTime);
  PhStepProfile::Part part(PhStepPart::Physics);
  _impl->physics->update(deltaTime);
}

PhPhysics2dRayHit PhScene2d::raycast(const PhVector2f &origin,
                                     const PhVector2f &direction,
                                     float distance, uint32_t mask) const {
  return _impl->physics->raycast(origin, direction, distance, mask);
}

bool PhScene2d::isPhysicsRunning() const { return _impl->physics->isRunning(); }

bool PhScene2d::dispatchEvent(const PhEvent &event) {
  if (auto *resize = std::get_if<PhViewportResizeEvent>(&event)) {
    setViewportSize(static_cast<int>(resize->width),
                    static_cast<int>(resize->height));
    if (_impl->fitCoverage)
      fitView(*_impl->fitCoverage);
  }
  return _impl->root->onEvent(event);
}

void PhScene2d::onSceneEvent(const PhEvent &event) { dispatchEvent(event); }

// A new node goes to the middle of the editor's view, in its parent's frame.
void PhScene2d::placeNewNode(PhSceneNode &parent, PhSceneNode &node) const {
  auto *to = dynamic_cast<PhNode2d *>(&parent);
  auto *placed = dynamic_cast<PhNode2d *>(&node);
  if (to && placed)
    placed->setPosition(to->worldToLocal(viewCenter()));
}

PhSceneNode *PhScene2d::rootSceneNode() const {
  return const_cast<PhScene2d *>(this)->rootNode();
}

PH_REGISTRATION {
  PhType<PhScene2d>("Scene2d")
      .module("Scene2d")
      .constructor<>()
      .base<PhScene>()
      .typeMeta(PhMeta::Description,
                "Sprites and shapes on a plane, seen by a 2D camera.")
      .typeMeta(PhMeta::SceneKind, "2D")
      .typeMeta(PhMeta::AssetIcon, "square-rotated")
      .typeMeta(PhMeta::AssetColor, "#e9c46a")
      .readOnlyProperty("rootNode",
                        [](const PhScene2d &s) {
                          return const_cast<PhNode2d *>(s.rootNode());
                        })
      .readOnlyProperty("componentTypeNames", &PhScene2d::componentTypeNames)
      .readOnlyProperty("componentTypeCatalog",
                        &PhScene2d::componentTypeCatalog)
      .readOnlyProperty("cameras", &PhScene2d::cameras)
      // Where the editor is looking: the editor's, not the scene's. Saved, a
      // pan would be an edit.
      .property("viewCenter", &PhScene2d::viewCenter, &PhScene2d::setViewCenter)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("viewScale", &PhScene2d::viewScale, &PhScene2d::setViewScale)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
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
      .method("describeComponentType", &PhScene2d::describeComponentType)
      .params({"typeName"})
      .method("fitView", &PhScene2d::fitView)
      .params({"coverage"})
      .defaults({0.9f})
      .method("setViewportSize", &PhScene2d::setViewportSize)
      .params({"width", "height"})
      .method("raycast", &PhScene2d::raycast)
      .params({"origin", "direction", "distance", "mask"})
      .defaults({0xffffffffu})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The nearest collider along a ray, while playing")
      .method("isPhysicsRunning", &PhScene2d::isPhysicsRunning)
      .meta(PhMeta::ReadOnly);
}
