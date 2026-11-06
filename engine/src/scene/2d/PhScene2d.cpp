#include "PhScene2d.hpp"
#include "PhCanvasComponent2d.hpp"
#include "PhCanvasSourceComponent2d.hpp"
#include "PhComponent2d.hpp"
#include "PhEvent.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhNode2d.hpp"
#include "PhPropertyInfo.hpp"
#include "PhRef.hpp"
#include "PhReflection.hpp"
#include "PhScene2dArchive.hpp"
#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <mutex>

namespace {

bool isConstructibleComponentType(PhTypeInfo *type, PhTypeInfo *base) {
  return type && base && !type->isAbstract() && type->isDerivedFrom(base) &&
         type->getConstructorCount() > 0;
}

std::map<std::string, PhVariant> metadataMap(PhTypeInfo *type) {
  std::map<std::string, PhVariant> result;
  if (!type)
    return result;
  for (const auto &[key, value] : type->getAllMetadata())
    result[key] = value;
  return result;
}

PhVariant propertyDescriptor(const PhPropertyInfo *property) {
  std::map<std::string, PhVariant> item;
  if (!property)
    return std::make_shared<std::map<std::string, PhVariant>>(std::move(item));
  item["name"] = property->getName();
  item["type"] = property->getType() ? property->getType()->getName()
                                     : std::string("<unknown>");
  item["readOnly"] = property->isReadOnly();

  std::map<std::string, PhVariant> metadata;
  for (const auto &key : property->getMetadataKeys())
    metadata[key] = property->getMetadata(key);
  item["metadata"] =
      std::make_shared<std::map<std::string, PhVariant>>(std::move(metadata));
  return std::make_shared<std::map<std::string, PhVariant>>(std::move(item));
}

std::vector<PhVariant> propertyDescriptors(PhTypeInfo *type) {
  std::vector<PhVariant> result;
  if (!type)
    return result;
  result.reserve(type->getPropertyCount());
  for (size_t i = 0; i < type->getPropertyCount(); ++i)
    result.push_back(propertyDescriptor(type->getPropertyAt(i)));
  return result;
}

std::string componentDisplayName(PhTypeInfo *type) {
  if (type && type->hasMetadata("nodePreset"))
    return type->getMetadata("nodePreset").toString();
  return type ? type->getName() : std::string();
}

std::string componentCategory(PhTypeInfo *type) {
  if (type && type->hasMetadata("presetCategory"))
    return type->getMetadata("presetCategory").toString();
  return "General";
}

std::vector<std::string>
componentTypeNamesForBase(const std::string &baseName) {
  std::vector<std::string> names;
  auto *base = PhTypeRegistry::getTypeByName(baseName);
  if (!base)
    return names;
  // The base itself, when it can be built: a component that runs a script is
  // one of these with a script in its slot, and there is no separate class for
  // it to appear as.
  if (isConstructibleComponentType(base, base))
    names.push_back(base->getName());
  for (auto *type : PhTypeRegistry::getAllDerivedTypes(base))
    if (isConstructibleComponentType(type, base))
      names.push_back(type->getName());
  std::ranges::sort(names);
  return names;
}

std::map<std::string, PhVariant>
describeComponentTypeForBase(const std::string &baseName,
                             const std::string &typeName) {
  std::map<std::string, PhVariant> result;
  auto *base = PhTypeRegistry::getTypeByName(baseName);
  auto *type = PhTypeRegistry::getTypeByName(typeName);
  if (!isConstructibleComponentType(type, base))
    return result;

  result["typeName"] = type->getName();
  result["displayName"] = componentDisplayName(type);
  result["category"] = componentCategory(type);
  result["abstract"] = type->isAbstract();
  result["constructible"] = true;
  result["constructorCount"] =
      static_cast<int64_t>(type->getConstructorCount());
  result["propertyCount"] = static_cast<int64_t>(type->getPropertyCount());
  result["metadata"] =
      std::make_shared<std::map<std::string, PhVariant>>(metadataMap(type));
  result["properties"] =
      std::make_shared<std::vector<PhVariant>>(propertyDescriptors(type));
  return result;
}

std::vector<PhVariant>
componentTypeCatalogForBase(const std::string &baseName) {
  std::vector<PhVariant> catalog;
  for (const auto &typeName : componentTypeNamesForBase(baseName)) {
    auto description = describeComponentTypeForBase(baseName, typeName);
    if (!description.empty())
      catalog.emplace_back(std::make_shared<std::map<std::string, PhVariant>>(
          std::move(description)));
  }
  return catalog;
}

} // namespace

struct PhScene2d::Impl {
  std::unique_ptr<PhNode2d> root;
  std::mutex renderMutex;
  std::vector<std::unique_ptr<PhNode2d>> pendingDestroyNodes;

  // Scene "void" background, shown behind all canvases.
  PhColor clearColor{0.1f, 0.1f, 0.1f, 1.0f};

  // Viewport transform (pan/zoom) maintained by PhCanvasControllerComponent2d
  float viewZoom = 1.0f;
  float viewOffsetX = 0.0f;
  float viewOffsetY = 0.0f;
  int viewportWidth = 800;
  int viewportHeight = 600;

  std::vector<PhComponent2d *> priorityHandlers;

  // Watched: a hovered node deleted by any path reads null.
  PhRef<PhNode2d> hoverNode;

  // Snapping starts on: laying surfaces out on a lattice is what the 2D scene
  // is for, and the drag modifier is there for the times it is in the way.
  bool snapEnabled = true;

  // Bumped once per runtime step so a canvas renders its master only once even
  // when several requests (viewport + outputs) consume it that step.
  uint64_t renderEpoch = 0;
};

PhScene2d::PhScene2d(SceneType type)
    : PhScene(type), _impl(std::make_unique<Impl>()) {
  _impl->root = std::make_unique<PhNode2d>("Root");
  _impl->root->setScene(this);
}

PhScene2d::PhScene2d() : PhScene2d(SceneType::Scene2D) {}

PhScene2d::~PhScene2d() {
  if (getSceneState() != SceneState::Stopped)
    stop();
  if (isLoaded())
    unload();
}

void PhScene2d::setClearColor(const PhColor &c) { _impl->clearColor = c; }
PhColor PhScene2d::getClearColor() const { return _impl->clearColor; }

PhNode2d *PhScene2d::getRootNode() { return _impl->root.get(); }
const PhNode2d *PhScene2d::getRootNode() const { return _impl->root.get(); }

PhNode2d *PhScene2d::createNode(const std::string &name) {
  return _impl->root ? _impl->root->createChild(name) : nullptr;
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
  if (!node)
    return nullptr;
  if (!node->createComponentWithProperties(componentTypeName, properties)) {
    removeNodeSafe(node);
    return nullptr;
  }
  return node;
}

std::vector<std::string> PhScene2d::getComponentTypeNames() const {
  return componentTypeNamesForBase("Component2d");
}

std::vector<PhVariant> PhScene2d::getComponentTypeCatalog() const {
  return componentTypeCatalogForBase("Component2d");
}

std::map<std::string, PhVariant>
PhScene2d::describeComponentType(const std::string &typeName) const {
  return describeComponentTypeForBase("Component2d", typeName);
}

std::vector<PhNode2d *> PhScene2d::getCanvases() const {
  std::vector<PhNode2d *> out;
  for (auto *child : _impl->root->getChildren())
    if (child && child->getComponent<PhCanvasComponent2d>())
      out.push_back(child);
  return out;
}

PhNode2d *PhScene2d::findCanvas(const std::string &name) const {
  if (name.empty())
    return nullptr;
  for (auto *canvas : getCanvases())
    if (canvas->getName() == name)
      return canvas;
  return nullptr;
}

PhNode2d *PhScene2d::findCanvasById(const std::string &id) const {
  if (id.empty())
    return nullptr;
  for (auto *canvas : getCanvases())
    if (canvas->getId() == id)
      return canvas;
  return nullptr;
}

PhNode2d *PhScene2d::enclosingCanvas(PhNode2d *node) {
  for (; node; node = node->getParent())
    if (node->getComponent<PhCanvasComponent2d>())
      return node;
  return nullptr;
}

namespace {
// The canvases `canvas` shows directly: its layers' sources. The walk stops at
// nested canvases, as the canvas's own drawing does -- they are not its
// content.
void collectShown(const PhScene2d &scene, const PhNode2d *node,
                  std::vector<PhNode2d *> &out) {
  for (size_t i = 0; i < node->getChildCount(); ++i) {
    auto *child = node->getChild(i);
    if (!child || child->getComponent<PhCanvasComponent2d>())
      continue;
    for (auto *source : child->getComponents<PhCanvasSourceComponent2d>())
      if (auto *shown = source->sourceCanvasNode())
        out.push_back(shown);
    collectShown(scene, child, out);
  }
}
} // namespace

bool PhScene2d::canvasShows(const PhNode2d *canvas,
                            const PhNode2d *other) const {
  std::vector<const PhNode2d *> visited;
  std::vector<const PhNode2d *> pending{canvas};
  while (!pending.empty()) {
    const PhNode2d *current = pending.back();
    pending.pop_back();
    if (!current ||
        std::find(visited.begin(), visited.end(), current) != visited.end())
      continue;
    visited.push_back(current);
    std::vector<PhNode2d *> shown;
    collectShown(*this, current, shown);
    for (auto *next : shown) {
      if (next == other)
        return true;
      pending.push_back(next);
    }
  }
  return false;
}

std::optional<PhRectf> PhScene2d::canvasesBounds() const {
  std::optional<PhRectf> bounds;
  for (auto *canvas : getCanvases()) {
    const PhRectf wb = canvas->worldBounds();
    bounds = bounds ? bounds->merged(wb) : wb;
  }
  return bounds;
}

void PhScene2d::fitView(float coverage) {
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

void PhScene2d::setViewZoom(float z) { _impl->viewZoom = z; }
float PhScene2d::getViewZoom() const { return _impl->viewZoom; }
void PhScene2d::setViewOffset(float x, float y) {
  _impl->viewOffsetX = x;
  _impl->viewOffsetY = y;
}
float PhScene2d::getViewOffsetX() const { return _impl->viewOffsetX; }
float PhScene2d::getViewOffsetY() const { return _impl->viewOffsetY; }
void PhScene2d::setViewportSize(int w, int h) {
  _impl->viewportWidth = w;
  _impl->viewportHeight = h;
}
int PhScene2d::getViewportWidth() const { return _impl->viewportWidth; }
int PhScene2d::getViewportHeight() const { return _impl->viewportHeight; }

bool PhScene2d::dispatchEvent(const PhEvent &event) {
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

void PhScene2d::addPriorityEventHandler(PhComponent2d *h) {
  if (!h)
    return;
  auto &v = _impl->priorityHandlers;
  if (std::find(v.begin(), v.end(), h) == v.end())
    v.push_back(h);
}

void PhScene2d::removePriorityEventHandler(PhComponent2d *h) {
  auto &v = _impl->priorityHandlers;
  v.erase(std::remove(v.begin(), v.end(), h), v.end());
}

void PhScene2d::onSceneLoad() { _impl->root->load(); }
void PhScene2d::onSceneUnload() { _impl->root->unload(); }
void PhScene2d::onSceneStart() { _impl->root->start(); }
void PhScene2d::onSceneStop() { _impl->root->stop(); }
void PhScene2d::onSceneUpdate(double dt) { _impl->root->update(dt); }
void PhScene2d::onSceneEvent(const PhEvent &event) { dispatchEvent(event); }

void PhScene2d::collectRenderNodes(PhNode2d *parent,
                                   std::vector<PhNode2d *> &out) const {
  if (!parent)
    return;

  // Painter's order: a later sibling draws over an earlier one.
  for (size_t i = 0; i < parent->getChildCount(); ++i) {
    auto *c = parent->getChild(i);
    if (!c || !c->isShown())
      continue;
    if (!c->hasFlag(PhNode2dFlag::HiddenInHierarchy))
      out.push_back(c);
    collectRenderNodes(c, out);
  }
}

// Visits exactly what nodeHasLiveContent below asks. The two have to agree: an
// object that says its content is live but is never updated leaves the scene
// redrawing an unchanging picture forever, and one updated without saying so
// changes while nothing redraws.
//
// Neither goes below a node that is not shown. Content there is not drawn, and
// taking its frames anyway is what kept every hidden movie decoding.
static void updateNodeContent(PhNode2d *node) {
  if (!node || !node->isShown())
    return;
  for (auto *comp : node->getAllComponents())
    if (comp && comp->isEnabled())
      comp->updateContent();
  for (size_t i = 0; i < node->getChildCount(); ++i)
    updateNodeContent(node->getChild(i));
}

void PhScene2d::updateContent() { updateNodeContent(_impl->root.get()); }

bool PhScene2d::saveToFile(const std::string &path) const {
  return PhScene2dArchive::saveToFile(*this, path);
}

PhArchive PhScene2d::saveArchive() const {
  return PhScene2dArchive::saveScene(*this);
}

bool PhScene2d::loadFromFile(const std::string &path) {
  return PhScene2dArchive::loadFromFile(*this, path);
}

namespace {
// `roots` and everything they show, each after the ones it shows. Depth first
// over "shows": a canvas comes once everything it shows has. A loop is refused
// by the layer that would close it, so a canvas met again while still open is
// simply not waited for.
std::vector<PhNode2d *>
canvasRenderOrder(const PhScene2d &scene,
                  const std::vector<PhNode2d *> &roots) {
  std::vector<PhNode2d *> order;
  std::vector<const PhNode2d *> open;
  auto visit = [&](auto &self, PhNode2d *node) -> void {
    if (std::find(order.begin(), order.end(), node) != order.end() ||
        std::find(open.begin(), open.end(), node) != open.end())
      return;
    open.push_back(node);
    std::vector<PhNode2d *> shown;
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

std::vector<PhNode2d *> targetCanvases(const PhScene2d &scene) {
  std::vector<PhNode2d *> out;
  for (auto *node : scene.getCanvases())
    if (auto *canvas = node->getComponent<PhCanvasComponent2d>();
        canvas && canvas->getTargetTexture())
      out.push_back(node);
  return out;
}
} // namespace

std::vector<PhNode2d *> PhScene2d::getCanvasRenderOrder() const {
  return canvasRenderOrder(*this, getCanvases());
}

void PhScene2d::renderCanvases(PhGpuCommandBuffer &cb) {
  for (auto *node : getCanvasRenderOrder())
    if (auto *canvas = node->getComponent<PhCanvasComponent2d>())
      canvas->render(cb);
}

bool PhScene2d::hasCanvasTargets() const {
  return !targetCanvases(*this).empty();
}

void PhScene2d::renderCanvasTargets(PhGpuCommandBuffer &cb, bool redraw) {
  const std::vector<PhNode2d *> targets = targetCanvases(*this);
  if (!redraw) {
    for (auto *node : targets)
      node->getComponent<PhCanvasComponent2d>()->writeTargetTexture(cb);
    return;
  }
  // Only these and what they show: a canvas nothing consumes this step is not
  // drawn for nothing.
  for (auto *node : canvasRenderOrder(*this, targets))
    if (auto *canvas = node->getComponent<PhCanvasComponent2d>())
      canvas->render(cb);
}

void PhScene2d::beginRenderEpoch() { ++_impl->renderEpoch; }
uint64_t PhScene2d::renderEpoch() const { return _impl->renderEpoch; }

static bool nodeHasLiveContent(const PhNode2d *node) {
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

bool PhScene2d::hasLiveContent() const {
  return nodeHasLiveContent(getRootNode());
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------

PhMatrix4f PhScene2d::computeOrtho() const {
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

PhVector2f PhScene2d::viewportToWorld(float x, float y) const {
  const float vpCx = static_cast<float>(_impl->viewportWidth) * 0.5f;
  const float vpCy = static_cast<float>(_impl->viewportHeight) * 0.5f;
  float z = _impl->viewZoom;
  if (z == 0.0f)
    z = 1.0f;
  const float wx = (x - vpCx - _impl->viewOffsetX) / z;
  const float wy = (-(y - vpCy) + _impl->viewOffsetY) / z;
  return {wx, wy};
}

void PhScene2d::renderOverlays(PhGpuCommandBuffer &cb,
                               const PhMatrix4f &ortho) {
  // Scene overlays first, so the selection's handles land on top of them: a
  // guide is something to line up against, not something to work over.
  std::vector<PhNode2d *> nodes;
  collectRenderNodes(_impl->root.get(), nodes);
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
bool pickable(const PhNode2d &node, uint32_t excludeFlags) {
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

PhNode2d *PhScene2d::pickNode(const PhVector2f &canvasPos,
                              uint32_t excludeFlags) const {
  std::vector<PhNode2d *> nodes;
  collectRenderNodes(_impl->root.get(), nodes);
  for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) {
    if (pickable(**it, excludeFlags) && (*it)->containsPoint(canvasPos))
      return *it;
  }
  return nullptr;
}

std::vector<PhNode2d *> PhScene2d::pickAllNodes(const PhVector2f &canvasPos,
                                                uint32_t excludeFlags) const {
  std::vector<PhNode2d *> nodes;
  collectRenderNodes(_impl->root.get(), nodes);
  std::vector<PhNode2d *> hits;
  for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) {
    if (pickable(**it, excludeFlags) && (*it)->containsPoint(canvasPos))
      hits.push_back(*it);
  }
  return hits;
}

std::vector<PhNode2d *>
PhScene2d::pickNodesInRect(const PhVector2f &corner0, const PhVector2f &corner1,
                           uint32_t excludeFlags) const {
  const PhRectf rect = PhRectf::fromMinMax(corner0, corner1);
  std::vector<PhNode2d *> nodes;
  collectRenderNodes(_impl->root.get(), nodes);
  std::vector<PhNode2d *> hits;
  for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) {
    PhNode2d *node = *it;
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
        node->getComponent<PhCanvasComponent2d>()
            ? std::ranges::all_of(
                  quad, [&](const auto &p) { return rect.contains(p); })
            : overlapsRect(quad, rect);
    if (hit)
      hits.push_back(node);
  }
  return hits;
}

void PhScene2d::setSnapEnabled(bool enabled) { _impl->snapEnabled = enabled; }
bool PhScene2d::isSnapEnabled() const { return _impl->snapEnabled; }

void PhScene2d::setHoverNode(PhNode2d *node) {
  _impl->hoverNode = PhRef<PhNode2d>(node);
}

// Taken out of the scene and waiting to be destroyed is not hovered either.
PhNode2d *PhScene2d::getHoverNode() const {
  PhNode2d *node = _impl->hoverNode.get();
  return node && node->getScene() == this ? node : nullptr;
}

void PhScene2d::removeNodeSafe(PhNode2d *node) {
  if (!node)
    return;
  std::lock_guard<std::mutex> lock(_impl->renderMutex);
  if (node->isStarted())
    node->stop();
  if (node->isLoaded())
    node->unload();
  // A node with no parent is the root, which the scene keeps.
  if (auto *parent = node->getParent())
    _impl->pendingDestroyNodes.push_back(parent->takeChild(node));
}

void PhScene2d::flushPendingDeletions() {
  // See PhScene3d::flushPendingDeletions.
  std::function<void(PhNode2d *)> invalidate = [&](PhNode2d *node) {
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

std::vector<PhObject *> PhScene2d::collectObjects() const {
  std::vector<PhObject *> out;
  std::function<void(PhNode2d *)> walk = [&](PhNode2d *node) {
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

PH_REGISTRATION {
  PhType<PhScene2d>("Scene2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhScene>()
      .type_meta(PhMeta::SceneKind, "2D")
      .type_meta(PhMeta::AssetIcon, "square")
      .type_meta(PhMeta::AssetColor, "#4ec9b0")
      .readonly_property("rootNode",
                         [](const PhScene2d &s) {
                           return const_cast<PhNode2d *>(s.getRootNode());
                         })
      .readonly_property("componentTypeNames",
                         &PhScene2d::getComponentTypeNames)
      .readonly_property("componentTypeCatalog",
                         &PhScene2d::getComponentTypeCatalog)
      .readonly_property("canvases", &PhScene2d::getCanvases)
      .readonly_property("viewportWidth",
                         [](const PhScene2d &s) {
                           return static_cast<int32_t>(s.getViewportWidth());
                         })
      .readonly_property("viewportHeight",
                         [](const PhScene2d &s) {
                           return static_cast<int32_t>(s.getViewportHeight());
                         })
      // Where the editor is looking and whether it snaps: the editor's, kept
      // in its session, not the scene's. Saved, a pan would be an edit.
      .property(
          "viewZoom", [](const PhScene2d &s) { return s.getViewZoom(); },
          [](PhScene2d &s, float v) { s.setViewZoom(v); })
      .meta(PhMeta::Transient, true)
      .property(
          "snapEnabled", [](const PhScene2d &s) { return s.isSnapEnabled(); },
          [](PhScene2d &s, bool v) { s.setSnapEnabled(v); })
      .meta(PhMeta::Transient, true)
      .readonly_property("viewOffsetX", &PhScene2d::getViewOffsetX)
      .readonly_property("viewOffsetY", &PhScene2d::getViewOffsetY)
      .property(
          "clearColor", [](const PhScene2d &s) { return s.getClearColor(); },
          [](PhScene2d &s, const PhColor &v) { s.setClearColor(v); })
      .method("getRootNode",
              static_cast<PhNode2d *(PhScene2d::*)()>(&PhScene2d::getRootNode))
      .method("createNode", &PhScene2d::createNode)
      .params({"name"})
      .defaults({"Node2d"})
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
      .method("getCanvases", &PhScene2d::getCanvases)
      .method("fitView", &PhScene2d::fitView)
      .params({"coverage"})
      .defaults({0.9f})
      .method("setViewZoom", &PhScene2d::setViewZoom)
      .params({"zoom"})
      .method("setViewOffset", &PhScene2d::setViewOffset)
      .params({"x", "y"})
      .method("setViewportSize", &PhScene2d::setViewportSize)
      .params({"width", "height"})
      .method("getViewportWidth", &PhScene2d::getViewportWidth)
      .method("getViewportHeight", &PhScene2d::getViewportHeight);
}
