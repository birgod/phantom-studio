#include "PhScene3d.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhComponent3d.hpp"
#include "PhEditorOverlayRenderer.hpp"
#include "PhEvent.hpp"
#include "PhGizmoComponent3d.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuTexture.hpp"
#include "PhGridRendererComponent3d.hpp"
#include "PhLightComponent3d.hpp"
#include "PhMeshRendererComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhRenderTexture.hpp"
#include <algorithm>
#include <functional>
#include <mutex>
#include <vector>

struct PhScene3d::Impl {
  std::unique_ptr<PhNode3d> rootNode;
  PhCameraComponent3d *activeCamera = nullptr;
  std::vector<PhLightComponent3d *> lights;

  PhColor clearColor = PhColor(0.2f, 0.2f, 0.2f, 1.0f);
  PhColor ambientLight = PhColor(0.1f, 0.1f, 0.1f, 1.0f);

  uint32_t viewportWidth = 1;
  uint32_t viewportHeight = 1;

  PhEditorOverlayRenderer overlayRenderer;
  bool editorOverlaysEnabled = false;
  std::vector<PhNode3d *> selectedNodes;

  std::vector<PhComponent3d *> priorityHandlers;

  std::mutex renderMutex;
  std::vector<std::unique_ptr<PhNode3d>> pendingDestroyNodes;
};

PhScene3d::PhScene3d()
    : PhScene(SceneType::Scene3D), _impl(std::make_unique<Impl>()) {
  _impl->rootNode = std::make_unique<PhNode3d>("Root");
  _impl->rootNode->setScene(this);
}

PhScene3d::~PhScene3d() = default;

void PhScene3d::setActiveCamera(PhCameraComponent3d *camera) {
  _impl->activeCamera = camera;
}
PhCameraComponent3d *PhScene3d::getActiveCamera() {
  return _impl->activeCamera;
}
const PhCameraComponent3d *PhScene3d::getActiveCamera() const {
  return _impl->activeCamera;
}

void PhScene3d::addLight(PhLightComponent3d *light) {
  if (!light)
    return;
  if (std::find(_impl->lights.begin(), _impl->lights.end(), light) !=
      _impl->lights.end())
    return;
  _impl->lights.push_back(light);
}
void PhScene3d::removeLight(PhLightComponent3d *light) {
  if (!light)
    return;
  _impl->lights.erase(
      std::remove(_impl->lights.begin(), _impl->lights.end(), light),
      _impl->lights.end());
}
std::vector<PhLightComponent3d *> PhScene3d::getLights() const {
  return _impl->lights;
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

uint32_t PhScene3d::getViewportWidth() const { return _impl->viewportWidth; }
uint32_t PhScene3d::getViewportHeight() const { return _impl->viewportHeight; }

void PhScene3d::setEditorOverlaysEnabled(bool enabled) {
  _impl->editorOverlaysEnabled = enabled;
}
bool PhScene3d::isEditorOverlaysEnabled() const {
  return _impl->editorOverlaysEnabled;
}

void PhScene3d::setSelectedNodes(std::vector<PhNode3d *> nodes) {
  _impl->selectedNodes = std::move(nodes);
}
const std::vector<PhNode3d *> &PhScene3d::getSelectedNodes() const {
  return _impl->selectedNodes;
}

void PhScene3d::onSceneLoad() {
  if (_impl->rootNode)
    _impl->rootNode->load();
}
void PhScene3d::onSceneUnload() {
  if (_impl->rootNode)
    _impl->rootNode->unload();
}
void PhScene3d::onSceneStart() {
  if (_impl->rootNode)
    _impl->rootNode->start();
}
void PhScene3d::onSceneStop() {
  if (_impl->rootNode)
    _impl->rootNode->stop();
  _impl->overlayRenderer.invalidate();
}
void PhScene3d::onSceneUpdate(double deltaTime) {
  if (_impl->rootNode)
    _impl->rootNode->update(deltaTime);
}

bool PhScene3d::dispatchEvent(const PhEvent &event) {
  if (auto *e = std::get_if<PhViewportResizeEvent>(&event)) {
    if (e->width > 0)
      _impl->viewportWidth = e->width;
    if (e->height > 0)
      _impl->viewportHeight = e->height;
  }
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

void PhScene3d::renderScene(PhGpuCommandBuffer &commandBuffer) {
  onSceneRender(commandBuffer);
}

void PhScene3d::onSceneRender(PhGpuCommandBuffer &commandBuffer) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);

  if (!_impl->activeCamera)
    return;

  PhMatrix4f viewProjection = _impl->activeCamera->getViewProjectionMatrix();
  PhMatrix4f viewInv = _impl->activeCamera->getViewMatrix().inverse();
  PhVector3f cameraPos(viewInv(0, 3), viewInv(1, 3), viewInv(2, 3));

  renderNode(getRootNode(), commandBuffer, viewProjection, cameraPos);

  // Gizmo: rendered by the component on the selected node
  if (_impl->rootNode) {
    auto *gizmo = _impl->rootNode->getComponentInChildren<PhGizmoComponent3d>();
    if (gizmo)
      gizmo->render(commandBuffer, viewProjection, cameraPos);
  }

  if (_impl->editorOverlaysEnabled) {
    _impl->overlayRenderer.render(commandBuffer, viewProjection, cameraPos,
                                  static_cast<float>(_impl->viewportWidth),
                                  static_cast<float>(_impl->viewportHeight),
                                  getRootNode(), _impl->activeCamera);
  }
}

void PhScene3d::renderFromCamera(PhGpuCommandBuffer &commandBuffer,
                                 PhCameraComponent3d &camera) {
  PhMatrix4f viewProjection = camera.getViewProjectionMatrix();
  PhMatrix4f viewInv = camera.getViewMatrix().inverse();
  PhVector3f cameraPos(viewInv(0, 3), viewInv(1, 3), viewInv(2, 3));
  renderNode(getRootNode(), commandBuffer, viewProjection, cameraPos);
}

void PhScene3d::collectTargetCameras(PhNode3d *node,
                                     std::vector<PhCameraComponent3d *> &out) {
  if (!node || !node->isActiveInHierarchy())
    return;
  for (auto *cam : node->getComponents<PhCameraComponent3d>())
    if (cam && cam->isEnabled() && cam->getTargetTexture())
      out.push_back(cam);
  for (size_t i = 0; i < node->getChildCount(); ++i)
    collectTargetCameras(node->getChild(i), out);
}

void PhScene3d::renderTargetTextures(PhGpuCommandBuffer &commandBuffer) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);

  std::vector<PhCameraComponent3d *> cameras;
  collectTargetCameras(getRootNode(), cameras);

  for (auto *cam : cameras) {
    auto texRef = cam->getTargetTexture();
    auto *rt = texRef.get();
    if (!rt)
      continue;

    PhGpuTexture *color = rt->getColorTarget();
    PhGpuTexture *depth = rt->getDepthTarget();
    if (!color || !color->isValid() || !depth || !depth->isValid())
      continue;

    if (rt->getHeight() > 0)
      cam->setAspectRatio(static_cast<float>(rt->getWidth()) /
                          static_cast<float>(rt->getHeight()));

    PhGpuColorTargetInfo colorInfo;
    if (PhGpuTexture *msaaColor = rt->getMsaaColorTarget()) {
      colorInfo.texture = msaaColor;
      colorInfo.resolveTexture = color;
    } else {
      colorInfo.texture = color;
    }
    colorInfo.clearColor = rt->getClearColor();
    colorInfo.clear = true;
    colorInfo.store = true;

    PhGpuDepthStencilTargetInfo depthInfo;
    depthInfo.texture = depth;
    depthInfo.clearDepth = 1.0f;
    depthInfo.clearDepthEnabled = true;
    depthInfo.storeDepth = false;

    if (!commandBuffer.beginRenderPass(&colorInfo, 1, &depthInfo))
      continue;
    renderFromCamera(commandBuffer, *cam);
    commandBuffer.endRenderPass();
  }
}

void PhScene3d::renderNode(PhNode3d *node, PhGpuCommandBuffer &commandBuffer,
                           const PhMatrix4f &viewProjection,
                           const PhVector3f &cameraPosition) {
  if (!node || !node->isActiveInHierarchy())
    return;

  for (auto *c : node->getAllComponents())
    if (c && c->isEnabled())
      c->render3d(commandBuffer, viewProjection, cameraPosition);

  for (size_t i = 0; i < node->getChildCount(); ++i)
    renderNode(node->getChild(i), commandBuffer, viewProjection,
               cameraPosition);
}

void PhScene3d::removeNodeSafe(PhNode3d *node) {
  if (!node || node->isDestroyPending())
    return;
  std::lock_guard<std::mutex> lock(_impl->renderMutex);
  node->destroyLater();
  if (node->getParent())
    node->getParent()->removeChild(node);
  _impl->pendingDestroyNodes.push_back(std::unique_ptr<PhNode3d>(node));
}

void PhScene3d::flushPendingDeletions() { _impl->pendingDestroyNodes.clear(); }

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

PH_REGISTRATION {
  PhType<PhScene3d>("PhScene3d")
      .constructor<>()
      .base_class<PhScene>()
      .property(
          "clearColor", [](const PhScene3d &s) { return s.getClearColor(); },
          [](PhScene3d &s, const PhColor &v) { s.setClearColor(v); })
      .property(
          "ambientLight",
          [](const PhScene3d &s) { return s.getAmbientLight(); },
          [](PhScene3d &s, const PhColor &v) { s.setAmbientLight(v); });
}
