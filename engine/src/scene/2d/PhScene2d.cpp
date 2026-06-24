#include "PhScene2d.hpp"
#include "PhCanvasComponent2d.hpp"
#include "PhComponent2d.hpp"
#include "PhEvent.hpp"
#include "PhGizmoComponent2d.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <functional>
#include <memory>
#include <mutex>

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

  PhNode2d *hoverNode = nullptr;

  // Bumped once per runtime step so a canvas renders its master only once even
  // when several requests (viewport + outputs) consume it that step.
  uint64_t renderEpoch = 0;
};

PhScene2d::PhScene2d()
    : PhScene(SceneType::Scene2D), _impl(std::make_unique<Impl>()) {
  _impl->root = std::make_unique<PhNode2d>("Root");
  _impl->root->setScene(this);
}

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

std::vector<PhNode2d *> PhScene2d::getCanvases() const {
  std::vector<PhNode2d *> out;
  for (auto *child : _impl->root->getChildren())
    if (child && child->getComponent<PhCanvasComponent2d>())
      out.push_back(child);
  return out;
}

bool PhScene2d::computeCanvasesBounds(PhVector2f &min, PhVector2f &max) const {
  bool any = false;
  for (auto *canvas : getCanvases()) {
    const auto &sz = canvas->size();
    const auto &piv = canvas->pivot();
    const float l = -piv.x() * sz.x(), r = (1 - piv.x()) * sz.x();
    const float t = -piv.y() * sz.y(), b = (1 - piv.y()) * sz.y();
    const PhMatrix4f w = canvas->getWorldMatrix();
    auto xf = [&](float x, float y) -> PhVector2f {
      return {w(0, 0) * x + w(0, 1) * y + w(0, 3),
              w(1, 0) * x + w(1, 1) * y + w(1, 3)};
    };
    const PhVector2f corners[4] = {xf(l, t), xf(r, t), xf(r, b), xf(l, b)};
    for (const auto &c : corners) {
      if (!any) {
        min = max = c;
        any = true;
      } else {
        min = {std::min(min.x(), c.x()), std::min(min.y(), c.y())};
        max = {std::max(max.x(), c.x()), std::max(max.y(), c.y())};
      }
    }
  }
  return any;
}

void PhScene2d::fitView(float coverage) {
  float vw = static_cast<float>(_impl->viewportWidth);
  float vh = static_cast<float>(_impl->viewportHeight);
  if (vw <= 0 || vh <= 0)
    return;
  PhVector2f min, max;
  if (!computeCanvasesBounds(min, max))
    return;
  const float bw = std::max(max.x() - min.x(), 1.0f);
  const float bh = std::max(max.y() - min.y(), 1.0f);
  const float cx = (min.x() + max.x()) * 0.5f;
  const float cy = (min.y() + max.y()) * 0.5f;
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

  // Topmost hierarchy item draws in front: emit later siblings first (behind).
  for (size_t i = parent->getChildCount(); i-- > 0;) {
    auto *c = parent->getChild(i);
    if (!c || !c->isActive())
      continue;
    if (!c->hasFlag(PhNode2dFlag::HiddenInHierarchy))
      out.push_back(c);
    collectRenderNodes(c, out);
  }
}

void PhScene2d::updateTextures() {
  std::vector<PhNode2d *> nodes;
  collectRenderNodes(_impl->root.get(), nodes);
  for (auto *node : nodes)
    for (auto *comp : node->getAllComponents())
      comp->updateTextures();
}

void PhScene2d::beginRenderEpoch() { ++_impl->renderEpoch; }
uint64_t PhScene2d::renderEpoch() const { return _impl->renderEpoch; }

static bool nodeHasLiveContent(const PhNode2d *node) {
  if (!node)
    return false;
  for (auto *comp : node->getAllComponents())
    if (comp && comp->hasLiveContent())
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
  for (auto *h : _impl->priorityHandlers) {
    if (auto *gizmo = dynamic_cast<PhGizmoComponent2d *>(h))
      gizmo->render(cb, ortho);
  }
}

PhNode2d *PhScene2d::pickNode(const PhVector2f &canvasPos,
                              uint32_t excludeFlags) const {
  std::vector<PhNode2d *> nodes;
  collectRenderNodes(_impl->root.get(), nodes);
  for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) {
    if (((*it)->getFlags() & excludeFlags) == 0 &&
        (*it)->containsPoint(canvasPos))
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
    if (((*it)->getFlags() & excludeFlags) == 0 &&
        (*it)->containsPoint(canvasPos))
      hits.push_back(*it);
  }
  return hits;
}

void PhScene2d::setHoverNode(PhNode2d *node) { _impl->hoverNode = node; }

PhNode2d *PhScene2d::getHoverNode() const { return _impl->hoverNode; }

void PhScene2d::removeNodeSafe(PhNode2d *node) {
  if (!node)
    return;
  // Drop the hover highlight if the removed subtree contains it
  for (auto *n = _impl->hoverNode; n; n = n->getParent()) {
    if (n == node) {
      _impl->hoverNode = nullptr;
      break;
    }
  }
  std::lock_guard<std::mutex> lock(_impl->renderMutex);
  if (node->isStarted())
    node->stop();
  if (node->isLoaded())
    node->unload();
  if (node->getParent())
    node->getParent()->removeChild(node);
  _impl->pendingDestroyNodes.push_back(std::unique_ptr<PhNode2d>(node));
}

void PhScene2d::flushPendingDeletions() { _impl->pendingDestroyNodes.clear(); }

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
  PhType<PhScene2d>("PhScene2d")
      .constructor<>()
      .base_class<PhScene>()
      .property(
          "clearColor", [](const PhScene2d &s) { return s.getClearColor(); },
          [](PhScene2d &s, const PhColor &v) { s.setClearColor(v); });
}
