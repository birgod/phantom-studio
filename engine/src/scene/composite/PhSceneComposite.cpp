#include "scene/composite/PhSceneComposite.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhRef.hpp"
#include "event/PhEvent.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPanelPainter.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhCanvasFeed.hpp"
#include "scene/PhComponentCatalog.hpp"
#include "scene/PhPanelFeed.hpp"
#include "scene/PhPointerBoard.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhTreePasses.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/PhLayerRenderTarget.hpp"
#include "scene/composite/PhSceneCompositeArchive.hpp"
#include "scene/composite/components/PhCameraSourceLayerComponent.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhCanvasSourceLayerComponent.hpp"
#include "scene/composite/components/PhControlLayerComponent.hpp"
#include "scene/composite/components/PhProgramLayerComponent.hpp"
#include "scene/composite/components/PhSceneInputLayerComponent.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>

struct PhSceneComposite::Impl {
  std::unique_ptr<PhLayer> root;
  std::mutex renderMutex;
  std::vector<std::unique_ptr<PhLayer>> pendingDestroyLayers;

  // Scene "void" background, shown behind all canvases.
  PhColor clearColor{0.1f, 0.1f, 0.1f, 1.0f};

  // Viewport transform (pan/zoom) maintained by
  // PhCanvasControllerLayerComponent
  float viewZoom = 1.0f;
  float viewOffsetX = 0.0f;
  float viewOffsetY = 0.0f;
  std::optional<float> fitCoverage; // none once it is moved
  PhVector2f fittedSize{0.0f, 0.0f};
  int viewportWidth = 800;
  int viewportHeight = 600;

  std::vector<PhLayerComponent *> priorityHandlers;

  // Watched: a hovered node deleted by any path reads null.
  PhRef<PhLayer> hoverLayer;

  // Snapping starts on: laying surfaces out on a lattice is what the 2D scene
  // is for, and the drag modifier is there for the times it is in the way.
  bool snapEnabled = true;

  // Bumped once per runtime step so a canvas renders its master only once even
  // when several requests (viewport + outputs) consume it that step.
  uint64_t renderEpoch = 0;

  // What each pointer pressed, and where across it that last was.
  struct Pointer {
    PhRef<PhLayer> pressed;
    PhRef<PhLayer> over; // one that is told of it unpressed (takesHover)
    PhVector2f uv{0.0f, 0.0f};
    PhVector2f pressedAt{0.0f, 0.0f}; // in the layer's pixels
  };
  std::map<int, Pointer> pointers;
};

PhSceneComposite::PhSceneComposite(SceneType type)
    : PhScene(type), _impl(std::make_unique<Impl>()) {
  _impl->root = std::make_unique<PhLayer>("Root");
  _impl->root->setScene(this);
}

PhSceneComposite::PhSceneComposite()
    : PhSceneComposite(SceneType::SceneComposite) {}

PhSceneComposite::~PhSceneComposite() {
  if (sceneState() != SceneState::Stopped)
    stop();
  if (isLoaded())
    unload();
}

void PhSceneComposite::setClearColor(const PhColor &c) {
  _impl->clearColor = c;
}
PhColor PhSceneComposite::clearColor() const { return _impl->clearColor; }

PhLayer *PhSceneComposite::rootLayer() { return _impl->root.get(); }
const PhLayer *PhSceneComposite::rootLayer() const { return _impl->root.get(); }

PhLayer *PhSceneComposite::createLayer(const std::string &name) {
  return _impl->root ? _impl->root->createChild(name) : nullptr;
}

PhLayer *
PhSceneComposite::createLayerWithComponent(const std::string &componentTypeName,
                                           const std::string &name) {
  return createLayerWithComponentProperties(componentTypeName, {}, name);
}

PhLayer *PhSceneComposite::createLayerWithComponentProperties(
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

  auto *node = createLayer(nodeName);
  if (!node)
    return nullptr;
  if (!node->createComponentWithProperties(componentTypeName, properties)) {
    removeLayerSafe(node);
    return nullptr;
  }
  return node;
}

std::vector<std::string> PhSceneComposite::componentTypeNames() const {
  return phComponentTypeNames("LayerComponent");
}

std::vector<PhVariant> PhSceneComposite::componentTypeCatalog() const {
  return phComponentTypeCatalog("LayerComponent");
}

std::map<std::string, PhVariant>
PhSceneComposite::describeComponentType(const std::string &typeName) const {
  return phDescribeComponentType("LayerComponent", typeName);
}

std::vector<PhLayer *> PhSceneComposite::canvases() const {
  std::vector<PhLayer *> out;
  for (auto *child : _impl->root->children())
    if (child && child->getComponent<PhCanvasLayerComponent>())
      out.push_back(child);
  return out;
}

PhLayer *PhSceneComposite::findCanvas(const std::string &name) const {
  if (name.empty())
    return nullptr;
  for (auto *canvas : canvases())
    if (canvas->name() == name)
      return canvas;
  return nullptr;
}

PhLayer *PhSceneComposite::findCanvasById(const std::string &id) const {
  if (id.empty())
    return nullptr;
  for (auto *canvas : canvases())
    if (canvas->id() == id)
      return canvas;
  return nullptr;
}

PhLayer *PhSceneComposite::canvasFor(const PhVector2f &world) const {
  const auto all = canvases();
  for (auto canvas = all.rbegin(); canvas != all.rend(); ++canvas)
    if ((*canvas)->containsPoint(world))
      return *canvas;
  return all.empty() ? nullptr : all.front();
}

PhLayer *PhSceneComposite::enclosingCanvas(PhLayer *node) {
  for (; node; node = node->parent())
    if (node->getComponent<PhCanvasLayerComponent>())
      return node;
  return nullptr;
}

namespace {
// The canvases `canvas` shows directly: its layers' sources. The walk stops at
// nested canvases, as the canvas's own drawing does -- they are not its
// content.
void collectShown(const PhSceneComposite &scene, const PhLayer *node,
                  std::vector<PhLayer *> &out) {
  for (size_t i = 0; i < node->childCount(); ++i) {
    auto *child = node->getChild(i);
    if (!child || child->getComponent<PhCanvasLayerComponent>())
      continue;
    for (auto *source : child->getComponents<PhCanvasSourceLayerComponent>())
      if (auto *shown = source->sourceCanvasLayer())
        out.push_back(shown);
    collectShown(scene, child, out);
  }
}
} // namespace

bool PhSceneComposite::canvasShows(const PhLayer *canvas,
                                   const PhLayer *other) const {
  std::vector<const PhLayer *> visited;
  std::vector<const PhLayer *> pending{canvas};
  while (!pending.empty()) {
    const PhLayer *current = pending.back();
    pending.pop_back();
    if (!current ||
        std::find(visited.begin(), visited.end(), current) != visited.end())
      continue;
    visited.push_back(current);
    std::vector<PhLayer *> shown;
    collectShown(*this, current, shown);
    for (auto *next : shown) {
      if (next == other)
        return true;
      pending.push_back(next);
    }
  }
  return false;
}

std::optional<PhRectf> PhSceneComposite::canvasesBounds() const {
  std::optional<PhRectf> bounds;
  for (auto *canvas : canvases()) {
    const PhRectf wb = canvas->worldBounds();
    bounds = bounds ? bounds->merged(wb) : wb;
  }
  return bounds;
}

void PhSceneComposite::fitView(float coverage) {
  _impl->fitCoverage = coverage;
  float vw = static_cast<float>(_impl->viewportWidth);
  float vh = static_cast<float>(_impl->viewportHeight);
  if (vw <= 0 || vh <= 0)
    return;
  const auto bounds = canvasesBounds();
  if (!bounds)
    return;
  const float bw = std::max(bounds->width(), 1.0f);
  const float bh = std::max(bounds->height(), 1.0f);
  const float cx = bounds->center().x();
  const float cy = bounds->center().y();
  const float zoom = std::min(vw / bw, vh / bh) * coverage;
  _impl->viewZoom = zoom;
  _impl->fittedSize = {bw / coverage, bh / coverage};
  // Center the bounds: world point (cx,cy) maps to the viewport center.
  _impl->viewOffsetX = -zoom * cx;
  _impl->viewOffsetY = zoom * cy;
}

bool PhSceneComposite::isViewFitted() const {
  return _impl->fitCoverage.has_value();
}

PhVector2f PhSceneComposite::fittedSize() const {
  return isViewFitted() ? _impl->fittedSize : PhVector2f(0.0f, 0.0f);
}
void PhSceneComposite::setViewZoom(float z) {
  _impl->viewZoom = z;
  _impl->fitCoverage.reset();
}
float PhSceneComposite::viewZoom() const { return _impl->viewZoom; }
void PhSceneComposite::setViewOffset(float x, float y) {
  _impl->viewOffsetX = x;
  _impl->viewOffsetY = y;
  _impl->fitCoverage.reset();
}
float PhSceneComposite::viewOffsetX() const { return _impl->viewOffsetX; }
float PhSceneComposite::viewOffsetY() const { return _impl->viewOffsetY; }
void PhSceneComposite::setViewportSize(int w, int h) {
  _impl->viewportWidth = w;
  _impl->viewportHeight = h;
}
int PhSceneComposite::viewportWidth() const { return _impl->viewportWidth; }
int PhSceneComposite::viewportHeight() const { return _impl->viewportHeight; }

bool PhSceneComposite::dispatchEvent(const PhEvent &event) {
  if (auto *e = std::get_if<PhViewportResizeEvent>(&event)) {
    if (e->width > 0)
      _impl->viewportWidth = static_cast<int>(e->width);
    if (e->height > 0)
      _impl->viewportHeight = static_cast<int>(e->height);
    if (_impl->fitCoverage)
      fitView(*_impl->fitCoverage);
  }
  for (auto *h : _impl->priorityHandlers)
    if (h && h->isEnabled() && h->onEvent(event))
      return true;
  if (_impl->root)
    return _impl->root->onEvent(event);
  return false;
}

void PhSceneComposite::addPriorityEventHandler(PhLayerComponent *h) {
  if (!h)
    return;
  auto &v = _impl->priorityHandlers;
  if (std::find(v.begin(), v.end(), h) == v.end())
    v.push_back(h);
}

void PhSceneComposite::removePriorityEventHandler(PhLayerComponent *h) {
  auto &v = _impl->priorityHandlers;
  v.erase(std::remove(v.begin(), v.end(), h), v.end());
}

void PhSceneComposite::onSceneLoad() { _impl->root->loadNode(); }
void PhSceneComposite::onSceneUnload() { _impl->root->unloadNode(); }
void PhSceneComposite::onSceneStart() { _impl->root->startNode(); }
void PhSceneComposite::onSceneStop() {
  if (PhPointerBoard::isWatched())
    for (const auto &[id, pointer] : _impl->pointers) {
      PhPointerReport report;
      report.pointer = id;
      PhPointerBoard::report(report);
    }
  _impl->pointers.clear();
  _impl->root->stopNode();
}
void PhSceneComposite::onSceneUpdate(double dt) {
  treePasses().update(*this, dt);
}
void PhSceneComposite::onSceneEvent(const PhEvent &event) {
  dispatchEvent(event);
}

void PhSceneComposite::collectRenderLayers(PhLayer *parent,
                                           std::vector<PhLayer *> &out) const {
  if (!parent)
    return;

  // Painter's order: a later sibling draws over an earlier one.
  for (size_t i = 0; i < parent->childCount(); ++i) {
    auto *c = parent->getChild(i);
    if (!c || !c->isShown())
      continue;
    if (!c->hasFlag(PhNodeFlag::HiddenInHierarchy))
      out.push_back(c);
    collectRenderLayers(c, out);
  }
}

void PhSceneComposite::updateContent() { treePasses().updateContent(*this); }

bool PhSceneComposite::saveToFile(const std::string &path) const {
  return PhSceneCompositeArchive::saveToFile(*this, path);
}

PhArchive PhSceneComposite::saveArchive() const {
  return PhSceneCompositeArchive::saveScene(*this);
}

bool PhSceneComposite::loadFromFile(const std::string &path) {
  return PhSceneCompositeArchive::loadFromFile(*this, path);
}

namespace {
// `roots` and everything they show, each after the ones it shows. Depth first
// over "shows": a canvas comes once everything it shows has. A loop is refused
// by the layer that would close it, so a canvas met again while still open is
// simply not waited for.
std::vector<PhLayer *> orderCanvases(const PhSceneComposite &scene,
                                     const std::vector<PhLayer *> &roots) {
  std::vector<PhLayer *> order;
  std::vector<const PhLayer *> open;
  auto visit = [&](auto &self, PhLayer *node) -> void {
    if (std::find(order.begin(), order.end(), node) != order.end() ||
        std::find(open.begin(), open.end(), node) != open.end())
      return;
    open.push_back(node);
    std::vector<PhLayer *> shown;
    collectShown(scene, node, shown);
    for (auto *next : shown)
      self(self, next);
    open.pop_back();
    order.push_back(node);
  };
  for (auto *node : roots)
    visit(visit, node);
  return order;
}

using CanvasFeeds = std::vector<std::shared_ptr<PhCanvasFeed>>;

// Those that somebody has the picture of without asking for it here: of a
// render texture, or of a feed.
std::vector<PhLayer *> targetCanvases(const PhSceneComposite &scene,
                                      const CanvasFeeds &feeds) {
  std::vector<PhLayer *> out;
  for (auto *node : scene.canvases())
    if (auto *canvas = node->getComponent<PhCanvasLayerComponent>();
        canvas && (canvas->targetTexture() ||
                   std::ranges::any_of(feeds, [&](const auto &feed) {
                     return feed->canvasId() == node->id();
                   })))
      out.push_back(node);
  return out;
}
} // namespace

std::vector<PhLayer *> PhSceneComposite::canvasRenderOrder() const {
  return orderCanvases(*this, canvases());
}

namespace {

// A canvas pixel (from the top-left) to the world: the canvas's frame is its
// rectangle about its pivot, y up -- the frame a canvas renders its master in
// (PhLayerRenderTarget).
PhMatrix4f canvasPixelToWorld(const PhLayer &canvas) {
  const PhVector2f size = canvas.size();
  const PhVector2f pivot = canvas.pivot();
  PhMatrix4f m = PhMatrix4f::Identity();
  m(1, 1) = -1.0f;
  m(0, 3) = -pivot.x() * size.x();
  m(1, 3) = (1.0f - pivot.y()) * size.y();
  return canvas.worldMatrix() * m;
}

// A layer's own frame to 0..1 across it, from its top-left.
PhMatrix4f layerToUv(const PhLayer &layer) {
  const PhVector2f size = layer.size();
  const PhVector2f pivot = layer.pivot();
  PhMatrix4f m = PhMatrix4f::Identity();
  if (size.x() <= 0.0f || size.y() <= 0.0f)
    return m;
  m(0, 0) = 1.0f / size.x();
  m(0, 3) = pivot.x();
  m(1, 1) = -1.0f / size.y();
  m(1, 3) = 1.0f - pivot.y();
  return m;
}

// The x and y rows of a 2D affine map held in a 4x4.
PhPointerAffine affineOf(const PhMatrix4f &m) {
  PhPointerAffine out;
  out.m[0] = m(0, 0);
  out.m[1] = m(0, 1);
  out.m[2] = m(0, 3);
  out.m[3] = m(1, 0);
  out.m[4] = m(1, 1);
  out.m[5] = m(1, 3);
  return out;
}

// How a source lays its picture on its layer, as the renderer draws it.
PhPointerPicture pictureOf(const PhTextureProvider2d &source) {
  PhPointerPicture picture;
  picture.content = source.contentRect();
  picture.source = source.sourceRect();
  picture.flipHorizontal = source.flipHorizontal();
  picture.flipVertical = source.flipVertical();
  return picture;
}

// What takes a pointer on this layer, if anything.
PhLayerComponent *pointerTaker(const PhLayer &layer) {
  for (auto *component : layer.eachComponent())
    if (component && component->isEnabled() && component->takesPointer())
      return component;
  return nullptr;
}

// Adds the routes of a canvas of `size` as they are on the one it is shown on,
// by a layer with its picture there.
void leadOn(std::vector<PhPointerRoute> &routes, const PhPointerAffine &toLayer,
            const PhPointerPicture &picture, const PhVector2f &size,
            std::vector<PhPointerRoute> inner) {
  if (size.x() <= 0.0f || size.y() <= 0.0f)
    return;
  // A pixel of the outer canvas to one of the shown.
  PhPointerAffine scale;
  scale.m[0] = size.x();
  scale.m[4] = size.y();
  const PhPointerAffine into =
      scale.after(picture.layerToTexture()).after(toLayer);
  for (PhPointerRoute &route : inner) {
    route.toLayer = route.toLayer.after(into);
    for (auto &clip : route.clips)
      clip.toLayer = clip.toLayer.after(into);
    route.clips.insert(route.clips.begin(), {toLayer, picture});
    routes.push_back(std::move(route));
  }
}

// Those of a picture of another scene, as a layer with `source` shows it.
void leadOnto(std::vector<PhPointerRoute> &routes,
              const PhPointerAffine &toLayer, const PhTextureProvider2d &source,
              const PhScenePicture &shown, const PhVector2f &size) {
  if (!shown.canvasId.empty()) {
    leadOn(routes, toLayer, pictureOf(source), size,
           PhPointerRoutes::of(shown.sceneId, shown.canvasId));
    return;
  }
  const auto camera = PhCameraFeed::findCamera(shown.cameraId);
  if (!camera || !camera->pointable)
    return;
  PhPointerRoute route;
  route.sceneId = camera->sceneId;
  route.cameraId = camera->cameraId;
  route.toLayer = toLayer;
  route.picture = pictureOf(source);
  route.aspect = size.y() > 0.0f ? size.x() / size.y() : 1.0f;
  routes.push_back(std::move(route));
}

// The routes through a canvas, in its pixels, topmost first: its controls and
// its camera layers, and through each Canvas Source, Program or Scene Input
// layer the routes of the canvas it shows. A canvas met again on the way (a
// loop, which shows nothing) adds none.
std::vector<PhPointerRoute>
routesThrough(PhLayer &canvas,
              std::map<PhLayer *, std::vector<PhPointerRoute>> &done,
              std::set<PhLayer *> &open) {
  if (const auto it = done.find(&canvas); it != done.end())
    return it->second;
  if (!open.insert(&canvas).second)
    return {};
  std::vector<PhLayer *> drawn;
  phCollectDrawLayers(&canvas, drawn);
  std::vector<PhPointerRoute> routes;
  const PhMatrix4f fromPixel = canvasPixelToWorld(canvas);
  // Drawn back to front: the topmost is the last.
  for (auto it = drawn.rbegin(); it != drawn.rend(); ++it) {
    PhLayer *layer = *it;
    const PhPointerAffine toLayer = affineOf(
        layerToUv(*layer) * layer->worldMatrix().inverse() * fromPixel);
    if (const auto *taker = pointerTaker(*layer)) {
      PhPointerRoute route;
      route.takesText = taker->takesText();
      route.anywhere = taker->isOpen();
      route.sceneId = layer->scene() ? layer->scene()->id() : std::string();
      route.layerId = layer->id();
      route.toLayer = toLayer;
      const PhVector2f size = layer->size();
      if (route.takesText && size.x() > 0.0f && size.y() > 0.0f)
        for (const auto &[name, rect, text] : taker->textPlaces())
          route.textPlaces.push_back({rect.x() / size.x(), rect.y() / size.y(),
                                      rect.width() / size.x(),
                                      rect.height() / size.y()});
      route.aspect = size.y() > 0.0f ? size.x() / size.y() : 1.0f;
      routes.push_back(std::move(route));
    } else if (auto *source =
                   layer->getEnabledComponent<PhCameraSourceLayerComponent>()) {
      const auto camera = PhCameraFeed::findCamera(source->sourceCamera());
      if (!camera || !camera->pointable)
        continue;
      PhPointerRoute route;
      route.sceneId = camera->sceneId;
      route.cameraId = camera->cameraId;
      route.toLayer = toLayer;
      route.picture = pictureOf(*source);
      const int height = source->pictureHeight();
      route.aspect = height > 0 ? static_cast<float>(source->pictureWidth()) /
                                      static_cast<float>(height)
                                : 1.0f;
      routes.push_back(std::move(route));
    } else if (auto *shown =
                   layer->getEnabledComponent<PhCanvasSourceLayerComponent>()) {
      PhLayer *inner = shown->sourceCanvasLayer();
      if (!inner || !inner->getComponent<PhCanvasLayerComponent>())
        continue;
      leadOn(routes, toLayer, pictureOf(*shown), inner->size(),
             routesThrough(*inner, done, open));
    } else if (auto *program =
                   layer->getEnabledComponent<PhProgramLayerComponent>()) {
      // What is on takes the pointer from the moment it comes in.
      leadOnto(routes, toLayer, *program, program->shownPicture(),
               program->shownSize());
    } else if (auto *input =
                   layer->getEnabledComponent<PhSceneInputLayerComponent>()) {
      leadOnto(routes, toLayer, *input, input->shownPicture(),
               input->shownSize());
    }
  }
  open.erase(&canvas);
  done[&canvas] = routes;
  return routes;
}

// To what takes the pointer first, then to the scripts of the layer. Any of
// them may take away components, the layer, or stop the scene.
void tellLayer(PhLayer &layer, const PhLayerPointer &pointer) {
  using Phase = PhScenePointer::Phase;
  std::vector<PhRef<PhLayerComponent>> components;
  for (auto *component : layer.allComponents())
    components.emplace_back(component);
  if (auto *taker = pointerTaker(layer))
    taker->onPointer(pointer);
  for (const auto &each : components) {
    auto *component = each.get();
    if (!component || !component->isEnabled())
      continue;
    switch (pointer.phase) {
    case Phase::Press:
      component->onPointerDown(pointer);
      break;
    case Phase::Release:
    case Phase::Cancel:
      component->onPointerUp(pointer);
      break;
    case Phase::Move:
      component->onPointerMove(pointer);
      break;
    case Phase::Scroll:
      component->onPointerScroll(pointer);
      break;
    }
  }
}

// To whoever watches the layer, or one above it, from a graph.
void reportPointer(const PhLayer &layer, const PhLayerPointer &pointer,
                   const PhVector2f &pressedAt, bool held) {
  if (!PhPointerBoard::isWatched())
    return;
  std::vector<std::string> chain;
  for (const PhLayer *each = &layer; each; each = each->parent())
    chain.push_back(each->id());
  PhPointerReport report;
  report.pointer = pointer.pointer;
  report.uv = {pointer.at.x() / pointer.size.x(),
               pointer.at.y() / pointer.size.y()};
  report.position = {pointer.at.x(), pointer.at.y(), 0.0f};
  report.grabbed = report.position;
  report.pressedAt = {pressedAt.x(), pressedAt.y(), 0.0f};
  if (held)
    report.held = chain;
  const bool inside = report.uv.x() >= 0.0f && report.uv.x() <= 1.0f &&
                      report.uv.y() >= 0.0f && report.uv.y() <= 1.0f;
  // Where a pointer goes that presses nothing is not told here, so it is over
  // the layer for as long as it does something to it.
  if (pointer.phase == PhScenePointer::Phase::Scroll) {
    report.over = chain;
    report.scroll = pointer.scroll.y();
    PhPointerBoard::report(report);
    report.scroll = 0.0f;
  }
  report.over = held && inside ? std::move(chain) : std::vector<std::string>();
  PhPointerBoard::report(report);
}

// The topmost control under a point of the world, on whichever canvas it is.
PhLayer *controlAt(const PhSceneComposite &scene, const PhVector2f &world) {
  const std::vector<PhLayer *> canvases = scene.canvases();
  for (auto canvas = canvases.rbegin(); canvas != canvases.rend(); ++canvas) {
    if (!(*canvas)->isShown() || !(*canvas)->containsPoint(world))
      continue;
    std::vector<PhLayer *> drawn;
    phCollectDrawLayers(*canvas, drawn);
    for (auto layer = drawn.rbegin(); layer != drawn.rend(); ++layer)
      if (const auto *taker = pointerTaker(**layer);
          taker && (taker->isOpen() || (*layer)->containsPoint(world)))
        return *layer;
  }
  return nullptr;
}

// The controls of a canvas as they look now. A look that is as it was is the
// one of the last picture, not made again.
std::shared_ptr<const PhPanelPicture> panelPicture(PhLayer &canvas) {
  const auto last = PhPanelFeed::latest(canvas.id());
  auto picture = std::make_shared<PhPanelPicture>();
  picture->sceneId = canvas.scene() ? canvas.scene()->id() : std::string();
  picture->size = canvas.size();
  const PhMatrix4f toPixel = canvasPixelToWorld(canvas).inverse();
  std::vector<PhLayer *> drawn;
  phCollectDrawLayers(&canvas, drawn);
  for (PhLayer *layer : drawn) {
    const auto *control = layer->getEnabledComponent<PhControlLayerComponent>();
    if (!control)
      continue;
    PhPanelPicture::Control one;
    one.layerId = layer->id();
    one.size = layer->size();
    one.opacity = layer->opacity();
    for (const PhLayer *in = layer->parent(); in && in != &canvas;
         in = in->parent())
      if (in->isDrawnAsOne())
        one.opacity *= in->opacity();
    one.takesPointer = control->takesPointer();
    for (auto &place : control->textPlaces())
      one.places.push_back(
          {std::move(place.name), place.rect, std::move(place.text)});
    one.takesText = control->takesText() && one.places.empty();
    one.isOpen = control->isOpen();
    one.text = control->text();
    // The layer's pixels are from its top-left, y down, as the canvas's are.
    PhMatrix4f fromCorner = PhMatrix4f::Identity();
    fromCorner(1, 1) = -1.0f;
    fromCorner(0, 3) = -layer->pivot().x() * one.size.x();
    fromCorner(1, 3) = (1.0f - layer->pivot().y()) * one.size.y();
    one.place = affineOf(toPixel * layer->worldMatrix() * fromCorner);
    one.lookRevision = control->lookRevision();
    const auto *before = last ? last->find(one.layerId) : nullptr;
    one.look =
        before && before->lookRevision == one.lookRevision
            ? before->look
            : std::make_shared<const std::string>(control->look().json());
    picture->controls.push_back(std::move(one));
  }
  return picture;
}

} // namespace

void PhSceneComposite::publishPointerRoutes() {
  // Republished whole: a canvas gone takes its routes with it.
  PhPointerRoutes::forgetScene(id());
  std::map<PhLayer *, std::vector<PhPointerRoute>> done;
  std::set<PhLayer *> open;
  for (PhLayer *canvas : canvases()) {
    auto routes = routesThrough(*canvas, done, open);
    if (!routes.empty())
      PhPointerRoutes::publish(id(), canvas->id(), std::move(routes));
    if (PhPanelFeed::isWatched(canvas->id()))
      PhPanelFeed::publish(canvas->id(), panelPicture(*canvas));
  }
}

void PhSceneComposite::pointer(const PhScenePointer &event) {
  if (sceneState() != SceneState::Running)
    return;
  using Phase = PhScenePointer::Phase;
  // Controls are worked with the first button; the others do nothing to them.
  if ((event.phase == Phase::Press || event.phase == Phase::Release) &&
      event.button != 0)
    return;
  auto &state = _impl->pointers[event.pointer];
  PhLayer *pressed = state.pressed.get();
  PhLayer *layer = pressed;
  if (event.viewPixel) {
    const PhVector2f world = viewportToWorld(event.pixel.x(), event.pixel.y());
    if (!layer && event.phase != Phase::Cancel)
      layer = controlAt(*this, world);
    if (layer)
      state.uv = affineOf(layerToUv(*layer) * layer->worldMatrix().inverse())
                     .apply(world.x(), world.y());
  } else if (!event.layerId.empty()) {
    if (!layer)
      layer = dynamic_cast<PhLayer *>(findObjectById(event.layerId));
    if (event.phase != Phase::Cancel && event.phase != Phase::Scroll)
      state.uv = event.uv;
  }
  const auto pointerOn = [&](const PhLayer &to, Phase phase) {
    PhLayerPointer told;
    told.phase = phase;
    told.pointer = event.pointer;
    told.button = event.button;
    told.size = {std::max(1.0f, to.size().x()), std::max(1.0f, to.size().y())};
    told.at = {state.uv.x() * told.size.x(), state.uv.y() * told.size.y()};
    told.scroll = event.scroll;
    return told;
  };
  // In all of these the state is left as it is to be before anybody is told:
  // they may stop the scene, which forgets it.
  if (!pressed &&
      (event.phase == Phase::Move || event.phase == Phase::Cancel)) {
    // Of a pointer that presses nothing hears only what asked to.
    PhLayer *under = event.phase == Phase::Move ? layer : nullptr;
    if (const auto *taker = under ? pointerTaker(*under) : nullptr;
        !taker || !taker->takesHover())
      under = nullptr;
    const PhRef<PhLayer> left = state.over;
    const PhRef<PhLayer> over(under);
    const PhLayerPointer moved =
        under ? pointerOn(*under, Phase::Move) : PhLayerPointer();
    const PhLayerPointer gone =
        left ? pointerOn(*left, Phase::Cancel) : PhLayerPointer();
    state.over = over;
    if (!under)
      _impl->pointers.erase(event.pointer);
    if (left && left.get() != under)
      if (auto *taker = pointerTaker(*left))
        taker->onPointer(gone);
    if (over && sceneState() == SceneState::Running)
      if (auto *taker = pointerTaker(*over))
        taker->onPointer(moved);
    return;
  }
  if (!layer) {
    if (!pressed)
      _impl->pointers.erase(event.pointer);
    return;
  }
  // A release of what was not pressed here is nobody's.
  if (!pressed && event.phase == Phase::Release) {
    if (!state.over)
      _impl->pointers.erase(event.pointer);
    return;
  }
  const PhLayerPointer told = pointerOn(*layer, event.phase);
  if (event.phase == Phase::Press) {
    state.pressed = PhRef<PhLayer>(layer);
    state.pressedAt = told.at;
  }
  const PhVector2f pressedAt = state.pressedAt;
  const bool held = state.pressed && event.phase != Phase::Release &&
                    event.phase != Phase::Cancel;
  if (!held)
    state.pressed = nullptr;
  if (event.phase == Phase::Cancel || (!held && !state.over))
    _impl->pointers.erase(event.pointer);
  reportPointer(*layer, told, pressedAt, held);
  tellLayer(*layer, told);
}

void PhSceneComposite::renderCanvases(PhGpuCommandBuffer &cb) {
  for (auto *node : canvasRenderOrder())
    if (auto *canvas = node->getComponent<PhCanvasLayerComponent>())
      canvas->render(cb);
}

bool PhSceneComposite::hasCanvasTargets() const {
  return !targetCanvases(*this, PhCanvasFeed::forScene(id())).empty();
}

void PhSceneComposite::renderCanvasTargets(PhGpuCommandBuffer &cb,
                                           bool redraw) {
  const CanvasFeeds feeds = PhCanvasFeed::forScene(id());
  const std::vector<PhLayer *> targets = targetCanvases(*this, feeds);
  // A new feed has no picture even of a scene that stands still.
  redraw = redraw || std::ranges::any_of(feeds, [](const auto &feed) {
             return !feed->hasFrame();
           });
  if (!redraw) {
    for (auto *node : targets)
      node->getComponent<PhCanvasLayerComponent>()->writeTargetTexture(cb);
    return;
  }
  // Only these and what they show: a canvas nothing consumes this step is not
  // drawn for nothing.
  for (auto *node : orderCanvases(*this, targets))
    if (auto *canvas = node->getComponent<PhCanvasLayerComponent>();
        canvas && canvas->render(cb))
      for (const auto &feed : feeds)
        if (feed->canvasId() == node->id())
          feed->publish(canvas->sharedGpuTexture());
}

void PhSceneComposite::beginRenderEpoch() { ++_impl->renderEpoch; }
uint64_t PhSceneComposite::renderEpoch() const { return _impl->renderEpoch; }

bool PhSceneComposite::hasLiveContent() const {
  return treePasses().hasLiveContent(*this);
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------

PhMatrix4f PhSceneComposite::computeOrtho() const {
  float z = _impl->viewZoom;
  float ox = _impl->viewOffsetX, oy = _impl->viewOffsetY;
  float vpW = static_cast<float>(std::max(_impl->viewportWidth, 1));
  float vpH = static_cast<float>(std::max(_impl->viewportHeight, 1));

  // Scene world → NDC: world origin at the viewport center (+pan), y up.
  PhMatrix4f ortho = PhMatrix4f::Zero();
  ortho(0, 0) = 2.0f * z / vpW;
  ortho(1, 1) = 2.0f * z / vpH;
  ortho(2, 2) = 1.0f;
  ortho(3, 3) = 1.0f;
  ortho(0, 3) = 2.0f * ox / vpW;
  ortho(1, 3) = -2.0f * oy / vpH;
  return ortho;
}

PhVector2f PhSceneComposite::viewportToWorld(float x, float y) const {
  const float vpCx = static_cast<float>(_impl->viewportWidth) * 0.5f;
  const float vpCy = static_cast<float>(_impl->viewportHeight) * 0.5f;
  float z = _impl->viewZoom;
  if (z == 0.0f)
    z = 1.0f;
  const float wx = (x - vpCx - _impl->viewOffsetX) / z;
  const float wy = (-(y - vpCy) + _impl->viewOffsetY) / z;
  return {wx, wy};
}

PhVector2f PhSceneComposite::worldToViewport(const PhVector2f &world) const {
  const float middleX = static_cast<float>(_impl->viewportWidth) * 0.5f;
  const float middleY = static_cast<float>(_impl->viewportHeight) * 0.5f;
  return {world.x() * _impl->viewZoom + middleX + _impl->viewOffsetX,
          -world.y() * _impl->viewZoom + middleY + _impl->viewOffsetY};
}

void PhSceneComposite::renderOverlays(PhGpuCommandBuffer &cb,
                                      const PhMatrix4f &ortho) {
  // Scene overlays first, so the selection's handles land on top of them: a
  // guide is something to line up against, not something to work over.
  std::vector<PhLayer *> nodes;
  collectRenderLayers(_impl->root.get(), nodes);
  for (auto *node : nodes)
    for (auto *component : node->eachComponent())
      if (component && component->isEnabled() && component->drawsSceneOverlay())
        component->renderOverlay(cb, ortho);

  for (auto *h : _impl->priorityHandlers)
    if (h && h->isEnabled())
      h->renderOverlay(cb, ortho);
}

namespace {

// A click lands on a node when nothing says otherwise. A lock says otherwise:
// it is a person putting a finished thing out of the way so they can work on
// what is behind it, and a pick that still lands there gives them a selection
// they cannot move -- which reads as the lock being broken.
//
// The pick simply carries on to the node underneath, so locking the backdrop
// is how you get at the layer beneath it. Only the viewport is affected: the
// outliner selects by id and never asks this question, so a locked node is
// still reachable there -- which is where its lock is switched back off.
bool pickable(const PhLayer &node, uint32_t excludeFlags) {
  return (node.flags() & excludeFlags) == 0 && !node.isLockedInHierarchy();
}

// Separating axes of an axis-aligned rectangle and a (rotated) quad.
bool overlapsRect(const std::array<PhVector2f, 4> &quad, const PhRectf &rect) {
  const std::array<PhVector2f, 4> box = {
      rect.min(), PhVector2f(rect.max().x(), rect.y()), rect.max(),
      PhVector2f(rect.x(), rect.max().y())};
  auto separated = [&](const PhVector2f &axis) {
    auto extent = [&](const std::array<PhVector2f, 4> &points) {
      float lo = points[0].dot(axis), hi = lo;
      for (const auto &p : points) {
        lo = std::min(lo, p.dot(axis));
        hi = std::max(hi, p.dot(axis));
      }
      return std::pair(lo, hi);
    };
    const auto [qLo, qHi] = extent(quad);
    const auto [bLo, bHi] = extent(box);
    return qHi < bLo || qLo > bHi;
  };
  if (separated({1.0f, 0.0f}) || separated({0.0f, 1.0f}))
    return false;
  for (size_t i = 0; i < 2; ++i) {
    const PhVector2f edge = quad[i + 1] - quad[i];
    if (edge.squaredNorm() > 1e-12f && separated({-edge.y(), edge.x()}))
      return false;
  }
  return true;
}

} // namespace

namespace {

// Who picks to select leaves out what is not to be: what a prefab made stands
// for the layer it is on then.
PhLayer *pickedAs(PhLayer *layer, uint32_t excludeFlags) {
  return excludeFlags & static_cast<uint32_t>(PhNodeFlag::NotSelectable)
             ? phPickedAs(layer)
             : layer;
}
// Once, however many of what a prefab made are hit.
void addPicked(std::vector<PhLayer *> &hits, PhLayer *layer,
               uint32_t excludeFlags) {
  PhLayer *hit = pickedAs(layer, excludeFlags);
  if (std::ranges::find(hits, hit) == hits.end())
    hits.push_back(hit);
}

} // namespace

PhLayer *PhSceneComposite::pickLayer(const PhVector2f &canvasPos,
                                     uint32_t excludeFlags) const {
  std::vector<PhLayer *> nodes;
  collectRenderLayers(_impl->root.get(), nodes);
  for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) {
    if (pickable(**it, excludeFlags) && (*it)->isShownAt(canvasPos))
      return pickedAs(*it, excludeFlags);
  }
  return nullptr;
}

std::vector<PhLayer *>
PhSceneComposite::pickAllLayers(const PhVector2f &canvasPos,
                                uint32_t excludeFlags) const {
  std::vector<PhLayer *> nodes;
  collectRenderLayers(_impl->root.get(), nodes);
  std::vector<PhLayer *> hits;
  for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) {
    if (pickable(**it, excludeFlags) && (*it)->isShownAt(canvasPos))
      addPicked(hits, *it, excludeFlags);
  }
  return hits;
}

std::vector<PhLayer *>
PhSceneComposite::pickLayersInRect(const PhVector2f &corner0,
                                   const PhVector2f &corner1,
                                   uint32_t excludeFlags) const {
  const PhRectf rect = PhRectf::fromMinMax(corner0, corner1);
  std::vector<PhLayer *> nodes;
  collectRenderLayers(_impl->root.get(), nodes);
  std::vector<PhLayer *> hits;
  for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) {
    PhLayer *node = *it;
    if (!pickable(*node, excludeFlags))
      continue;
    const bool isCanvas = node->getComponent<PhCanvasLayerComponent>();
    // Where it is seen, as it lies in the canvas, possibly rotated.
    const auto isHit = [&](const PhVectorTransform &part) {
      using PhVectorTransforms::moved;
      const std::array<PhVector2f, 4> quad = {
          moved(part, {0.0f, 0.0f}), moved(part, {1.0f, 0.0f}),
          moved(part, {1.0f, 1.0f}), moved(part, {0.0f, 1.0f})};
      return isCanvas
                 ? std::ranges::all_of(
                       quad, [&](const auto &p) { return rect.contains(p); })
                 : overlapsRect(quad, rect);
    };
    if (std::ranges::any_of(node->shownParts(), isHit))
      addPicked(hits, node, excludeFlags);
  }
  return hits;
}

void PhSceneComposite::setSnapEnabled(bool enabled) {
  _impl->snapEnabled = enabled;
}
bool PhSceneComposite::isSnapEnabled() const { return _impl->snapEnabled; }

void PhSceneComposite::setHoverLayer(PhLayer *node) {
  _impl->hoverLayer = PhRef<PhLayer>(node);
}

// Taken out of the scene and waiting to be destroyed is not hovered either.
PhLayer *PhSceneComposite::hoverLayer() const {
  PhLayer *node = _impl->hoverLayer.get();
  return node && node->scene() == this ? node : nullptr;
}

void PhSceneComposite::removeLayerSafe(PhLayer *node) {
  if (!node)
    return;
  std::lock_guard<std::mutex> lock(_impl->renderMutex);
  if (node->isStarted())
    node->stopNode();
  if (node->isLoaded())
    node->unloadNode();
  // A node with no parent is the root, which the scene keeps.
  if (auto *parent = node->parent())
    _impl->pendingDestroyLayers.push_back(parent->takeChild(node));
}

void PhSceneComposite::flushPendingDeletions() {
  for (auto &node : _impl->pendingDestroyLayers)
    node->invalidateTreeRefs();
  _impl->pendingDestroyLayers.clear();
}

std::vector<PhObject *> PhSceneComposite::collectObjects() const {
  std::vector<PhObject *> out;
  std::function<void(PhLayer *)> walk = [&](PhLayer *node) {
    if (!node)
      return;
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

// A new layer goes to the middle of the view, unless it stays on its parent:
// a layer that took its parent's size covers it where it is, and a parent the
// view is not looking at keeps the layer at its own middle.
void PhSceneComposite::placeNewNode(PhSceneNode &parent,
                                    PhSceneNode &node) const {
  auto *to = dynamic_cast<PhLayer *>(&parent);
  auto *placed = dynamic_cast<PhLayer *>(&node);
  const int width = viewportWidth();
  const int height = viewportHeight();
  if (!to || !placed || width <= 0 || height <= 0)
    return;
  const bool nested = to != rootLayer();
  if (nested && placed->size() == to->size())
    return;
  const PhVector2f center = viewportToWorld(width * 0.5f, height * 0.5f);
  if (nested && !to->containsPoint(center))
    return;
  const PhMatrix4f inverse = to->worldMatrix().inverse();
  placed->setPosition(
      {inverse(0, 0) * center.x() + inverse(0, 1) * center.y() + inverse(0, 3),
       inverse(1, 0) * center.x() + inverse(1, 1) * center.y() +
           inverse(1, 3)});
}

PhSceneNode *PhSceneComposite::rootSceneNode() const {
  return const_cast<PhSceneComposite *>(this)->rootLayer();
}

PH_REGISTRATION {
  PhType<PhSceneComposite>("SceneComposite")
      .module("SceneComposite")
      .constructor<>()
      .base<PhScene>()
      .typeMeta(
          PhMeta::Description,
          "Layers stacked into one picture: video, cameras, images and text.")
      .typeMeta(PhMeta::SceneKind, "Composite")
      .typeMeta(PhMeta::AssetIcon, "square")
      .typeMeta(PhMeta::AssetColor, "#4ec9b0")
      .readOnlyProperty("rootLayer",
                        [](const PhSceneComposite &s) {
                          return const_cast<PhLayer *>(s.rootLayer());
                        })
      .readOnlyProperty("componentTypeNames",
                        &PhSceneComposite::componentTypeNames)
      .readOnlyProperty("componentTypeCatalog",
                        &PhSceneComposite::componentTypeCatalog)
      .readOnlyProperty("canvases", &PhSceneComposite::canvases)
      .readOnlyProperty("viewportWidth",
                        [](const PhSceneComposite &s) {
                          return static_cast<int32_t>(s.viewportWidth());
                        })
      .readOnlyProperty("viewportHeight",
                        [](const PhSceneComposite &s) {
                          return static_cast<int32_t>(s.viewportHeight());
                        })
      // Where the editor is looking and whether it snaps: the editor's, kept
      // in its session, not the scene's. Saved, a pan would be an edit.
      .property("viewZoom", &PhSceneComposite::viewZoom,
                &PhSceneComposite::setViewZoom)
      .meta(PhMeta::Transient)
      .property("snapEnabled", &PhSceneComposite::isSnapEnabled,
                &PhSceneComposite::setSnapEnabled)
      .meta(PhMeta::Transient)
      .readOnlyProperty("viewOffsetX", &PhSceneComposite::viewOffsetX)
      .readOnlyProperty("viewOffsetY", &PhSceneComposite::viewOffsetY)
      .property("clearColor", &PhSceneComposite::clearColor,
                &PhSceneComposite::setClearColor)
      .method("createLayer", &PhSceneComposite::createLayer)
      .params({"name"})
      .defaults({"Layer"})
      .method("createLayerWithComponent",
              &PhSceneComposite::createLayerWithComponent)
      .params({"componentTypeName", "name"})
      .defaults({std::string()})
      .method("createLayerWithComponentProperties",
              &PhSceneComposite::createLayerWithComponentProperties)
      .params({"componentTypeName", "properties", "name"})
      .defaults({std::string()})
      .method("describeComponentType", &PhSceneComposite::describeComponentType)
      .params({"typeName"})
      .method("fitView", &PhSceneComposite::fitView)
      .params({"coverage"})
      .defaults({0.9f})
      .method("setViewZoom", &PhSceneComposite::setViewZoom)
      .params({"zoom"})
      .method("setViewOffset", &PhSceneComposite::setViewOffset)
      .params({"x", "y"})
      .method("setViewportSize", &PhSceneComposite::setViewportSize)
      .params({"width", "height"});
}
