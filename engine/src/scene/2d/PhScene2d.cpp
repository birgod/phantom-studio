#include "PhScene2d.hpp"
#include "PhComponent2d.hpp"
#include "PhEngine.hpp"
#include "PhEvent.hpp"
#include "PhGizmoComponent2d.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhSpriteRendererComponent2d.hpp"
#include <algorithm>
#include <bit>
#include <functional>
#include <memory>
#include <mutex>

struct PhScene2d::Impl {
  std::unique_ptr<PhNode2d> root;
  std::mutex renderMutex;
  std::vector<std::unique_ptr<PhNode2d>> pendingDestroyNodes;

  int canvasWidth = 1920;
  int canvasHeight = 1080;
  PhColor clearColor{0.1f, 0.1f, 0.1f, 1.0f};

  // Viewport transform (pan/zoom) maintained by PhCanvasControllerComponent2d
  float viewZoom = 1.0f;
  float viewOffsetX = 0.0f;
  float viewOffsetY = 0.0f;
  int viewportWidth = 800;
  int viewportHeight = 600;

  std::vector<PhComponent2d *> priorityHandlers;

  PhNode2d *hoverNode = nullptr;

  // Canvas GPU render target (Sampler | ColorTarget, canvas-sized)
  std::unique_ptr<PhGpuTexture> canvasTexture;     // resolved, sampled
  std::unique_ptr<PhGpuTexture> canvasMsaaTexture; // MSAA render target
  std::unique_ptr<PhGpuSampler> canvasSampler;
};

PhScene2d::PhScene2d()
    : PhScene(SceneType::Scene2D), _impl(std::make_unique<Impl>()) {
  _impl->root = std::make_unique<PhNode2d>("Root");
  _impl->root->setScene(this);
  setRenderTargetSize(static_cast<uint32_t>(_impl->canvasWidth),
                      static_cast<uint32_t>(_impl->canvasHeight));
}

PhScene2d::~PhScene2d() {
  if (getSceneState() != SceneState::Stopped)
    stop();
  if (isLoaded())
    unload();
}

void PhScene2d::setCanvasSize(int w, int h) {
  _impl->canvasWidth = w;
  _impl->canvasHeight = h;
  // Invalidate canvas GPU texture so it gets recreated at new size
  _impl->canvasTexture.reset();
  _impl->canvasSampler.reset();
  setRenderTargetSize(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
}
int PhScene2d::getCanvasWidth() const { return _impl->canvasWidth; }
int PhScene2d::getCanvasHeight() const { return _impl->canvasHeight; }

void PhScene2d::setClearColor(const PhColor &c) { _impl->clearColor = c; }
PhColor PhScene2d::getClearColor() const { return _impl->clearColor; }

PhNode2d *PhScene2d::getRootNode() { return _impl->root.get(); }
const PhNode2d *PhScene2d::getRootNode() const { return _impl->root.get(); }

void PhScene2d::fitViewToCanvas(float coverage) {
  float vw = static_cast<float>(_impl->viewportWidth);
  float vh = static_cast<float>(_impl->viewportHeight);
  float cw = static_cast<float>(_impl->canvasWidth);
  float ch = static_cast<float>(_impl->canvasHeight);
  if (vw <= 0 || vh <= 0 || cw <= 0 || ch <= 0)
    return;
  _impl->viewZoom = std::min(vw / cw, vh / ch) * coverage;
  _impl->viewOffsetX = 0.0f;
  _impl->viewOffsetY = 0.0f;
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
// Canvas GPU texture
// ---------------------------------------------------------------------------

bool PhScene2d::ensureCanvasGpu() {
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;

  int w = _impl->canvasWidth, h = _impl->canvasHeight;
  if (_impl->canvasTexture && _impl->canvasTexture->isValid() &&
      static_cast<int>(_impl->canvasTexture->width()) == w &&
      static_cast<int>(_impl->canvasTexture->height()) == h)
    return true;

  _impl->canvasTexture.reset();
  _impl->canvasMsaaTexture.reset();
  _impl->canvasSampler.reset();

  auto *dev = gs->getDevice();

  auto tex = dev->newTexture();
  tex->setType(PhGpuTextureType::Texture2D);
  tex->setFormat(PhGpuTextureFormat::RGBA8);
  tex->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
  tex->setSize(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
  // Full mip chain: regenerated after each canvas pass so minified
  // (zoomed-out) viewport sampling stays clean.
  tex->setMipLevels(static_cast<uint32_t>(
      std::bit_width(static_cast<uint32_t>(std::max(w, h)))));
  if (!tex->create())
    return false;

  // MSAA target rendered into, then resolved to canvasTexture.
  const PhGpuSampleCount sampleCount = gs->getMsaaSampleCount();
  std::unique_ptr<PhGpuTexture> msaa;
  if (sampleCount != PhGpuSampleCount::Count1) {
    msaa = dev->newTexture();
    msaa->setType(PhGpuTextureType::Texture2D);
    msaa->setFormat(PhGpuTextureFormat::RGBA8);
    msaa->setUsage(PhGpuTextureUsage::ColorTarget);
    msaa->setSize(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
    msaa->setMipLevels(1);
    msaa->setSampleCount(sampleCount);
    if (!msaa->create())
      return false;
  }

  // Minification: trilinear via the mip chain. Magnification: nearest, so
  // individual canvas pixels stay visible when zoomed in.
  auto sampler = dev->newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Linear);
  sampler->setMagFilter(PhGpuSamplerFilter::Nearest);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!sampler->create())
    return false;

  _impl->canvasTexture = std::move(tex);
  _impl->canvasMsaaTexture = std::move(msaa);
  _impl->canvasSampler = std::move(sampler);
  return true;
}

PhGpuTexture *PhScene2d::getCanvasGpuTexture() const {
  return _impl->canvasTexture.get();
}

PhGpuSampler *PhScene2d::getCanvasGpuSampler() const {
  return _impl->canvasSampler.get();
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------

PhMatrix4f PhScene2d::computeOrtho() const {
  float z = _impl->viewZoom;
  float ox = _impl->viewOffsetX, oy = _impl->viewOffsetY;
  float cw = static_cast<float>(_impl->canvasWidth);
  float ch = static_cast<float>(_impl->canvasHeight);
  float vpW = static_cast<float>(std::max(_impl->viewportWidth, 1));
  float vpH = static_cast<float>(std::max(_impl->viewportHeight, 1));

  PhMatrix4f ortho = PhMatrix4f::Zero();
  ortho(0, 0) = 2.0f * z / vpW;
  ortho(1, 1) = 2.0f * z / vpH;
  ortho(2, 2) = 1.0f;
  ortho(3, 3) = 1.0f;
  ortho(0, 3) = 2.0f * ox / vpW - z * cw / vpW;
  ortho(1, 3) = -z * ch / vpH - 2.0f * oy / vpH;
  return ortho;
}

void PhScene2d::renderSprites(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) {
  std::vector<PhNode2d *> nodes;
  collectRenderNodes(_impl->root.get(), nodes);

  for (auto *node : nodes)
    for (auto *comp : node->getAllComponents())
      comp->render2d(cb, ortho);
}

void PhScene2d::renderOverlays(PhGpuCommandBuffer &cb,
                               const PhMatrix4f &ortho) {
  for (auto *h : _impl->priorityHandlers) {
    if (auto *gizmo = dynamic_cast<PhGizmoComponent2d *>(h))
      gizmo->render(cb, ortho);
  }
}

bool PhScene2d::renderToCanvas(PhGpuCommandBuffer &cb) {
  if (!ensureCanvasGpu())
    return false;

  float cw = static_cast<float>(_impl->canvasWidth);
  float ch = static_cast<float>(_impl->canvasHeight);

  PhGpuColorTargetInfo colorTarget;
  if (_impl->canvasMsaaTexture) {
    colorTarget.texture = _impl->canvasMsaaTexture.get();
    colorTarget.resolveTexture = _impl->canvasTexture.get();
  } else {
    colorTarget.texture = _impl->canvasTexture.get();
  }
  colorTarget.clearColor = PhColor{0.0f, 0.0f, 0.0f, 0.0f};
  colorTarget.clear = true;
  colorTarget.store = true;

  if (!cb.beginRenderPass(&colorTarget, 1, nullptr))
    return false;

  cb.setViewport({0.0f, 0.0f, cw, ch});
  cb.setScissor({0, 0, _impl->canvasWidth, _impl->canvasHeight});

  // Canvas-space ortho: (0,0)→NDC(-1,-1), (cw,ch)→NDC(+1,+1)
  PhMatrix4f canvasOrtho = PhMatrix4f::Zero();
  canvasOrtho(0, 0) = 2.0f / cw;
  canvasOrtho(1, 1) = 2.0f / ch;
  canvasOrtho(2, 2) = 1.0f;
  canvasOrtho(3, 3) = 1.0f;
  canvasOrtho(0, 3) = -1.0f;
  canvasOrtho(1, 3) = -1.0f;

  renderSprites(cb, canvasOrtho);

  cb.endRenderPass();
  return true;
}

void PhScene2d::renderScene(PhGpuCommandBuffer &cb) {
  PhMatrix4f ortho = computeOrtho();
  renderSprites(cb, ortho);
  renderOverlays(cb, ortho);
}

void PhScene2d::onSceneRender(PhGpuCommandBuffer &cb) { renderScene(cb); }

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
          [](PhScene2d &s, const PhColor &v) { s.setClearColor(v); })
      .property(
          "canvasWidth", [](const PhScene2d &s) { return s.getCanvasWidth(); },
          [](PhScene2d &s, int w) { s.setCanvasSize(w, s.getCanvasHeight()); })
      .property(
          "canvasHeight",
          [](const PhScene2d &s) { return s.getCanvasHeight(); },
          [](PhScene2d &s, int h) { s.setCanvasSize(s.getCanvasWidth(), h); });
}
