#include "PhScene3d.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhEditorOverlayRenderer.hpp"
#include "PhGizmoRenderer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGridRendererComponent3d.hpp"
#include "PhLightComponent3d.hpp"
#include "PhMeshRendererComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <mutex>
#include <vector>

struct PhScene3d::Impl {
  std::unique_ptr<PhNode3d> rootNode;
  PhCameraComponent3d *activeCamera = nullptr;
  std::vector<PhLightComponent3d *> lights;

  PhColor clearColor = PhColor(0.2f, 0.2f, 0.2f, 1.0f);
  PhColor ambientLight = PhColor(0.1f, 0.1f, 0.1f, 1.0f);

  PhNode3d *gizmoNode = nullptr;
  PhGizmoRenderer gizmoRenderer;
  int gizmoHighlightAxis = -1;

  PhEditorOverlayRenderer overlayRenderer;
  bool editorOverlaysEnabled = false;

  // Protects scene graph traversal against concurrent modification
  std::mutex renderMutex;
  std::vector<std::unique_ptr<PhNode3d>> pendingDestroyNodes;
};

PhScene3d::PhScene3d()
    : PhScene(SceneType::Scene3D), _impl(std::make_unique<Impl>()) {
  _impl->rootNode = std::make_unique<PhNode3d>("Root");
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
  if (!light) {
    return;
  }

  // Check if already added
  auto it = std::find(_impl->lights.begin(), _impl->lights.end(), light);
  if (it != _impl->lights.end()) {
    return;
  }

  _impl->lights.push_back(light);
}

void PhScene3d::removeLight(PhLightComponent3d *light) {
  if (!light) {
    return;
  }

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
  _impl->gizmoRenderer.invalidate();
  _impl->overlayRenderer.invalidate();
}

void PhScene3d::onSceneUpdate(double deltaTime) {
  if (_impl->rootNode)
    _impl->rootNode->update(deltaTime);
}

void PhScene3d::onSceneEvent(const PhEvent &event) {
  if (_impl->rootNode)
    _impl->rootNode->onEvent(event);
}

void PhScene3d::renderScene(PhGpuCommandBuffer &commandBuffer) {
  onSceneRender(commandBuffer);
}

void PhScene3d::onSceneRender(PhGpuCommandBuffer &commandBuffer) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);

  if (!_impl->activeCamera) {
    return;
  }

  PhMatrix4f viewProjection = _impl->activeCamera->getViewProjectionMatrix();

  // Camera world position: inverse(view)[3].xyz
  PhMatrix4f viewInv = _impl->activeCamera->getViewMatrix().inverse();
  PhVector3f cameraPos(viewInv(0, 3), viewInv(1, 3), viewInv(2, 3));

  renderNode(getRootNode(), commandBuffer, viewProjection, cameraPos);

  if (_impl->gizmoNode) {
    PhMatrix4f worldMat = _impl->gizmoNode->getWorldMatrix();
    PhVector3f gizmoPos(worldMat(0, 3), worldMat(1, 3), worldMat(2, 3));
    _impl->gizmoRenderer.render(commandBuffer, viewProjection, gizmoPos,
                                cameraPos, _impl->gizmoHighlightAxis);
  }

  if (_impl->editorOverlaysEnabled) {
    _impl->overlayRenderer.render(commandBuffer, viewProjection, cameraPos,
                                  getRootNode(), _impl->activeCamera);
  }
}

void PhScene3d::renderNode(PhNode3d *node, PhGpuCommandBuffer &commandBuffer,
                           const PhMatrix4f &viewProjection,
                           const PhVector3f &cameraPosition) {
  if (!node || !node->isActiveInHierarchy())
    return;

  auto meshRenderers = node->getComponents<PhMeshRendererComponent3d>();
  for (auto *meshRenderer : meshRenderers) {
    if (meshRenderer && meshRenderer->isEnabled())
      meshRenderer->render(commandBuffer, viewProjection, cameraPosition);
  }

  auto gridRenderers = node->getComponents<PhGridRendererComponent3d>();
  for (auto *gridRenderer : gridRenderers) {
    if (gridRenderer && gridRenderer->isEnabled())
      gridRenderer->render(commandBuffer, viewProjection, cameraPosition);
  }

  for (size_t i = 0; i < node->getChildCount(); ++i)
    renderNode(node->getChild(i), commandBuffer, viewProjection,
               cameraPosition);
}

void PhScene3d::setGizmoNode(PhNode3d *node) {
  _impl->gizmoNode = node;
  if (node)
    _impl->gizmoRenderer.buildGeometry();
}

PhNode3d *PhScene3d::getGizmoNode() const { return _impl->gizmoNode; }

void PhScene3d::setGizmoHighlightAxis(int axis) {
  _impl->gizmoHighlightAxis = axis;
}

void PhScene3d::setGizmoMode(GizmoMode mode) {
  _impl->gizmoRenderer.setMode(mode);
}

GizmoMode PhScene3d::getGizmoMode() const {
  return _impl->gizmoRenderer.getMode();
}

PhGizmoRenderer *PhScene3d::getGizmoRenderer() {
  return &_impl->gizmoRenderer;
}

void PhScene3d::setEditorOverlaysEnabled(bool enabled) {
  _impl->editorOverlaysEnabled = enabled;
}

bool PhScene3d::isEditorOverlaysEnabled() const {
  return _impl->editorOverlaysEnabled;
}

void PhScene3d::removeNodeSafe(PhNode3d *node) {
  if (!node || node->isDestroyPending())
    return;
  // Block until any in-progress render finishes, then detach from the tree.
  // The unique_ptr takes ownership; actual deletion is deferred to
  // flushPendingDeletions() at the render/main-thread sync point.
  std::lock_guard<std::mutex> lock(_impl->renderMutex);
  node->destroyLater();
  if (node->getParent())
    node->getParent()->removeChild(node);
  _impl->pendingDestroyNodes.push_back(std::unique_ptr<PhNode3d>(node));
}

void PhScene3d::flushPendingDeletions() {
  // Clearing unique_ptrs recursively deletes each node and its entire subtree.
  _impl->pendingDestroyNodes.clear();
}

PH_REGISTRATION {
  PhType<PhScene3d>("PhScene3d").constructor<>().base_class<PhScene>();
}
