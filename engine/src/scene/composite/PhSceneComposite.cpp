#include "scene/composite/PhSceneComposite.hpp"

#include "core/PhRef.hpp"
#include "event/PhEvent.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhComponentCatalog.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/PhLayerRenderTarget.hpp"
#include "scene/composite/PhSceneCompositeArchive.hpp"
#include "scene/composite/components/PhCameraSourceLayerComponent.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhCanvasSourceLayerComponent.hpp"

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
};

PhSceneComposite::PhSceneComposite(SceneType type)
    : PhScene(type), _impl(std::make_unique<Impl>()) {
  _impl->root = std::make_unique<PhLayer>("Root");
  _impl->root->setScene(this);
}

PhSceneComposite::PhSceneComposite()
    : PhSceneComposite(SceneType::SceneComposite) {}

PhSceneComposite::~PhSceneComposite() {
  if (getSceneState() != SceneState::Stopped)
    stop();
  if (isLoaded())
    unload();
}

void PhSceneComposite::setClearColor(const PhColor &c) {
  _impl->clearColor = c;
}
PhColor PhSceneComposite::getClearColor() const { return _impl->clearColor; }

PhLayer *PhSceneComposite::getRootLayer() { return _impl->root.get(); }
const PhLayer *PhSceneComposite::getRootLayer() const {
  return _impl->root.get();
}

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

std::vector<std::string> PhSceneComposite::getComponentTypeNames() const {
  return phComponentTypeNames("LayerComponent");
}

std::vector<PhVariant> PhSceneComposite::getComponentTypeCatalog() const {
  return phComponentTypeCatalog("LayerComponent");
}

std::map<std::string, PhVariant>
PhSceneComposite::describeComponentType(const std::string &typeName) const {
  return phDescribeComponentType("LayerComponent", typeName);
}

std::vector<PhLayer *> PhSceneComposite::getCanvases() const {
  std::vector<PhLayer *> out;
  for (auto *child : _impl->root->getChildren())
    if (child && child->getComponent<PhCanvasLayerComponent>())
      out.push_back(child);
  return out;
}

PhLayer *PhSceneComposite::findCanvas(const std::string &name) const {
  if (name.empty())
    return nullptr;
  for (auto *canvas : getCanvases())
    if (canvas->getName() == name)
      return canvas;
  return nullptr;
}

PhLayer *PhSceneComposite::findCanvasById(const std::string &id) const {
  if (id.empty())
    return nullptr;
  for (auto *canvas : getCanvases())
    if (canvas->getId() == id)
      return canvas;
  return nullptr;
}

PhLayer *PhSceneComposite::enclosingCanvas(PhLayer *node) {
  for (; node; node = node->getParent())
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
  for (size_t i = 0; i < node->getChildCount(); ++i) {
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
  for (auto *canvas : getCanvases()) {
    const PhRectf wb = canvas->worldBounds();
    bounds = bounds ? bounds->merged(wb) : wb;
  }
  return bounds;
}

void PhSceneComposite::fitView(float coverage) {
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
  // Center the bounds: world point (cx,cy) maps to the viewport center.
  _impl->viewOffsetX = -zoom * cx;
  _impl->viewOffsetY = zoom * cy;
}

void PhSceneComposite::setViewZoom(float z) { _impl->viewZoom = z; }
float PhSceneComposite::getViewZoom() const { return _impl->viewZoom; }
void PhSceneComposite::setViewOffset(float x, float y) {
  _impl->viewOffsetX = x;
  _impl->viewOffsetY = y;
}
float PhSceneComposite::getViewOffsetX() const { return _impl->viewOffsetX; }
float PhSceneComposite::getViewOffsetY() const { return _impl->viewOffsetY; }
void PhSceneComposite::setViewportSize(int w, int h) {
  _impl->viewportWidth = w;
  _impl->viewportHeight = h;
}
int PhSceneComposite::getViewportWidth() const { return _impl->viewportWidth; }
int PhSceneComposite::getViewportHeight() const {
  return _impl->viewportHeight;
}

bool PhSceneComposite::dispatchEvent(const PhEvent &event) {
  if (auto *e = std::get_if<PhViewportResizeEvent>(&event)) {
    if (e->width > 0)
      _impl->viewportWidth = static_cast<int>(e->width);
    if (e->height > 0)
      _impl->viewportHeight = static_cast<int>(e->height);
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

void PhSceneComposite::onSceneLoad() { _impl->root->sceneLoad(); }
void PhSceneComposite::onSceneUnload() { _impl->root->sceneUnload(); }
void PhSceneComposite::onSceneStart() { _impl->root->sceneStart(); }
void PhSceneComposite::onSceneStop() { _impl->root->sceneStop(); }
void PhSceneComposite::onSceneUpdate(double dt) {
  _impl->root->sceneUpdate(dt);
}
void PhSceneComposite::onSceneEvent(const PhEvent &event) {
  dispatchEvent(event);
}

void PhSceneComposite::collectRenderLayers(PhLayer *parent,
                                           std::vector<PhLayer *> &out) const {
  if (!parent)
    return;

  // Painter's order: a later sibling draws over an earlier one.
  for (size_t i = 0; i < parent->getChildCount(); ++i) {
    auto *c = parent->getChild(i);
    if (!c || !c->isShown())
      continue;
    if (!c->hasFlag(PhNodeFlag::HiddenInHierarchy))
      out.push_back(c);
    collectRenderLayers(c, out);
  }
}

// Visits exactly what nodeHasLiveContent below asks. The two have to agree: an
// object that says its content is live but is never updated leaves the scene
// redrawing an unchanging picture forever, and one updated without saying so
// changes while nothing redraws.
//
// Neither goes below a node that is not shown. Content there is not drawn, and
// taking its frames anyway is what kept every hidden movie decoding.
static void updateLayerContent(PhLayer *node) {
  if (!node || !node->isShown())
    return;
  for (auto *comp : node->getAllComponents())
    if (comp && comp->isEnabled())
      comp->updateContent();
  for (size_t i = 0; i < node->getChildCount(); ++i)
    updateLayerContent(node->getChild(i));
}

void PhSceneComposite::updateContent() {
  updateLayerContent(_impl->root.get());
}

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
std::vector<PhLayer *> canvasRenderOrder(const PhSceneComposite &scene,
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

std::vector<PhLayer *> targetCanvases(const PhSceneComposite &scene) {
  std::vector<PhLayer *> out;
  for (auto *node : scene.getCanvases())
    if (auto *canvas = node->getComponent<PhCanvasLayerComponent>();
        canvas && canvas->getTargetTexture())
      out.push_back(node);
  return out;
}
} // namespace

std::vector<PhLayer *> PhSceneComposite::getCanvasRenderOrder() const {
  return canvasRenderOrder(*this, getCanvases());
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
  return canvas.getWorldMatrix() * m;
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

// The routes through a canvas, in its pixels, topmost first: its camera
// layers, and through each Canvas Source layer the routes of the canvas it
// shows. A canvas met again on the way (a loop, which shows nothing) adds
// none.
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
        layerToUv(*layer) * layer->getWorldMatrix().inverse() * fromPixel);
    if (auto *source =
            layer->getEnabledComponent<PhCameraSourceLayerComponent>()) {
      const auto camera = PhCameraFeed::findCamera(source->getSourceCamera());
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
      if (!inner || !inner->getComponent<PhCanvasLayerComponent>() ||
          inner->size().x() <= 0.0f || inner->size().y() <= 0.0f)
        continue;
      // This canvas's pixel to the shown canvas's pixel.
      const PhPointerPicture picture = pictureOf(*shown);
      PhPointerAffine scale;
      scale.m[0] = inner->size().x();
      scale.m[4] = inner->size().y();
      const PhPointerAffine into =
          scale.after(picture.layerToTexture()).after(toLayer);
      for (PhPointerRoute route : routesThrough(*inner, done, open)) {
        route.toLayer = route.toLayer.after(into);
        for (auto &clip : route.clips)
          clip.toLayer = clip.toLayer.after(into);
        route.clips.insert(route.clips.begin(), {toLayer, picture});
        routes.push_back(std::move(route));
      }
    }
  }
  open.erase(&canvas);
  done[&canvas] = routes;
  return routes;
}

} // namespace

void PhSceneComposite::publishPointerRoutes() {
  // Republished whole: a canvas gone takes its routes with it.
  PhPointerRoutes::forgetScene(getId());
  std::map<PhLayer *, std::vector<PhPointerRoute>> done;
  std::set<PhLayer *> open;
  for (PhLayer *canvas : getCanvases()) {
    auto routes = routesThrough(*canvas, done, open);
    if (!routes.empty())
      PhPointerRoutes::publish(getId(), canvas->getId(), std::move(routes));
  }
}

void PhSceneComposite::renderCanvases(PhGpuCommandBuffer &cb) {
  for (auto *node : getCanvasRenderOrder())
    if (auto *canvas = node->getComponent<PhCanvasLayerComponent>())
      canvas->render(cb);
}

bool PhSceneComposite::hasCanvasTargets() const {
  return !targetCanvases(*this).empty();
}

void PhSceneComposite::renderCanvasTargets(PhGpuCommandBuffer &cb,
                                           bool redraw) {
  const std::vector<PhLayer *> targets = targetCanvases(*this);
  if (!redraw) {
    for (auto *node : targets)
      node->getComponent<PhCanvasLayerComponent>()->writeTargetTexture(cb);
    return;
  }
  // Only these and what they show: a canvas nothing consumes this step is not
  // drawn for nothing.
  for (auto *node : canvasRenderOrder(*this, targets))
    if (auto *canvas = node->getComponent<PhCanvasLayerComponent>())
      canvas->render(cb);
}

void PhSceneComposite::beginRenderEpoch() { ++_impl->renderEpoch; }
uint64_t PhSceneComposite::renderEpoch() const { return _impl->renderEpoch; }

static bool nodeHasLiveContent(const PhLayer *node) {
  if (!node || !node->isShown())
    return false;
  for (auto *comp : node->getAllComponents())
    if (comp && comp->isEnabled() && comp->hasLiveContent())
      return true;
  for (size_t i = 0; i < node->getChildCount(); ++i)
    if (nodeHasLiveContent(node->getChild(i)))
      return true;
  return false;
}

bool PhSceneComposite::hasLiveContent() const {
  return nodeHasLiveContent(getRootLayer());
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

void PhSceneComposite::renderOverlays(PhGpuCommandBuffer &cb,
                                      const PhMatrix4f &ortho) {
  // Scene overlays first, so the selection's handles land on top of them: a
  // guide is something to line up against, not something to work over.
  std::vector<PhLayer *> nodes;
  collectRenderLayers(_impl->root.get(), nodes);
  for (auto *node : nodes)
    for (auto *component : node->getAllComponents())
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
  return (node.getFlags() & excludeFlags) == 0 && !node.isLockedInHierarchy();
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

PhLayer *PhSceneComposite::pickLayer(const PhVector2f &canvasPos,
                                     uint32_t excludeFlags) const {
  std::vector<PhLayer *> nodes;
  collectRenderLayers(_impl->root.get(), nodes);
  for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) {
    if (pickable(**it, excludeFlags) && (*it)->containsPoint(canvasPos))
      return *it;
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
    if (pickable(**it, excludeFlags) && (*it)->containsPoint(canvasPos))
      hits.push_back(*it);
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
    // The node's rectangle as it lies in the canvas, possibly rotated.
    const PhRectf local = node->localBounds();
    const PhMatrix4f world = node->getWorldMatrix();
    std::array<PhVector2f, 4> quad;
    const PhVector2f corners[4] = {local.min(),
                                   {local.max().x(), local.y()},
                                   local.max(),
                                   {local.x(), local.max().y()}};
    for (size_t i = 0; i < 4; ++i)
      quad[i] = {world(0, 0) * corners[i].x() + world(0, 1) * corners[i].y() +
                     world(0, 3),
                 world(1, 0) * corners[i].x() + world(1, 1) * corners[i].y() +
                     world(1, 3)};

    const bool hit =
        node->getComponent<PhCanvasLayerComponent>()
            ? std::ranges::all_of(
                  quad, [&](const auto &p) { return rect.contains(p); })
            : overlapsRect(quad, rect);
    if (hit)
      hits.push_back(node);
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
PhLayer *PhSceneComposite::getHoverLayer() const {
  PhLayer *node = _impl->hoverLayer.get();
  return node && node->getScene() == this ? node : nullptr;
}

void PhSceneComposite::removeLayerSafe(PhLayer *node) {
  if (!node)
    return;
  std::lock_guard<std::mutex> lock(_impl->renderMutex);
  if (node->isStarted())
    node->sceneStop();
  if (node->isLoaded())
    node->sceneUnload();
  // A node with no parent is the root, which the scene keeps.
  if (auto *parent = node->getParent())
    _impl->pendingDestroyLayers.push_back(parent->takeChild(node));
}

void PhSceneComposite::flushPendingDeletions() {
  // See PhScene3d::flushPendingDeletions.
  std::function<void(PhLayer *)> invalidate = [&](PhLayer *node) {
    node->invalidateRefs();
    for (auto *c : node->getAllComponents())
      c->invalidateRefs();
    for (auto *child : node->getChildren())
      invalidate(child);
  };
  for (auto &node : _impl->pendingDestroyLayers)
    invalidate(node.get());
  _impl->pendingDestroyLayers.clear();
}

std::vector<PhObject *> PhSceneComposite::collectObjects() const {
  std::vector<PhObject *> out;
  std::function<void(PhLayer *)> walk = [&](PhLayer *node) {
    if (!node)
      return;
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

// A new layer goes to the middle of the view, unless it stays on its parent:
// a layer that took its parent's size covers it where it is, and a parent the
// view is not looking at keeps the layer at its own middle.
void PhSceneComposite::placeNewNode(PhSceneNode &parent,
                                    PhSceneNode &node) const {
  auto *to = dynamic_cast<PhLayer *>(&parent);
  auto *placed = dynamic_cast<PhLayer *>(&node);
  const int width = getViewportWidth();
  const int height = getViewportHeight();
  if (!to || !placed || width <= 0 || height <= 0)
    return;
  const bool nested = to != getRootLayer();
  if (nested && placed->size() == to->size())
    return;
  const PhVector2f center = viewportToWorld(width * 0.5f, height * 0.5f);
  if (nested && !to->containsPoint(center))
    return;
  const PhMatrix4f inverse = to->getWorldMatrix().inverse();
  placed->setPosition(
      {inverse(0, 0) * center.x() + inverse(0, 1) * center.y() + inverse(0, 3),
       inverse(1, 0) * center.x() + inverse(1, 1) * center.y() +
           inverse(1, 3)});
}

PhSceneNode *PhSceneComposite::getRootSceneNode() const {
  return const_cast<PhSceneComposite *>(this)->getRootLayer();
}

PH_REGISTRATION {
  PhType<PhSceneComposite>("SceneComposite")
      .module("SceneComposite")
      .constructor<>()
      .base_class<PhScene>()
      .type_meta(PhMeta::SceneKind, "Composite")
      .type_meta(PhMeta::AssetIcon, "square")
      .type_meta(PhMeta::AssetColor, "#4ec9b0")
      .readonly_property("rootLayer",
                         [](const PhSceneComposite &s) {
                           return const_cast<PhLayer *>(s.getRootLayer());
                         })
      .readonly_property("componentTypeNames",
                         &PhSceneComposite::getComponentTypeNames)
      .readonly_property("componentTypeCatalog",
                         &PhSceneComposite::getComponentTypeCatalog)
      .readonly_property("canvases", &PhSceneComposite::getCanvases)
      .readonly_property("viewportWidth",
                         [](const PhSceneComposite &s) {
                           return static_cast<int32_t>(s.getViewportWidth());
                         })
      .readonly_property("viewportHeight",
                         [](const PhSceneComposite &s) {
                           return static_cast<int32_t>(s.getViewportHeight());
                         })
      // Where the editor is looking and whether it snaps: the editor's, kept
      // in its session, not the scene's. Saved, a pan would be an edit.
      .property(
          "viewZoom", [](const PhSceneComposite &s) { return s.getViewZoom(); },
          [](PhSceneComposite &s, float v) { s.setViewZoom(v); })
      .meta(PhMeta::Transient, true)
      .property(
          "snapEnabled",
          [](const PhSceneComposite &s) { return s.isSnapEnabled(); },
          [](PhSceneComposite &s, bool v) { s.setSnapEnabled(v); })
      .meta(PhMeta::Transient, true)
      .readonly_property("viewOffsetX", &PhSceneComposite::getViewOffsetX)
      .readonly_property("viewOffsetY", &PhSceneComposite::getViewOffsetY)
      .property(
          "clearColor",
          [](const PhSceneComposite &s) { return s.getClearColor(); },
          [](PhSceneComposite &s, const PhColor &v) { s.setClearColor(v); })
      .method("getRootLayer", static_cast<PhLayer *(PhSceneComposite::*)()>(
                                  &PhSceneComposite::getRootLayer))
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
      .method("getComponentTypeNames", &PhSceneComposite::getComponentTypeNames)
      .method("getComponentTypeCatalog",
              &PhSceneComposite::getComponentTypeCatalog)
      .method("describeComponentType", &PhSceneComposite::describeComponentType)
      .params({"typeName"})
      .method("getCanvases", &PhSceneComposite::getCanvases)
      .method("fitView", &PhSceneComposite::fitView)
      .params({"coverage"})
      .defaults({0.9f})
      .method("setViewZoom", &PhSceneComposite::setViewZoom)
      .params({"zoom"})
      .method("setViewOffset", &PhSceneComposite::setViewOffset)
      .params({"x", "y"})
      .method("setViewportSize", &PhSceneComposite::setViewportSize)
      .params({"width", "height"})
      .method("getViewportWidth", &PhSceneComposite::getViewportWidth)
      .method("getViewportHeight", &PhSceneComposite::getViewportHeight);
}
