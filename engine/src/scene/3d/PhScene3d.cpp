#include "PhScene3d.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhCameraVisualization.hpp"
#include "PhComponent3d.hpp"
#include "PhEditorOverlayRenderer.hpp"
#include "PhEvent.hpp"
#include "PhGizmoComponent3d.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuTexture.hpp"
#include "PhGridRendererComponent3d.hpp"
#include "PhLightComponent3d.hpp"
#include "PhMesh3d.hpp"
#include "PhMeshRendererComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhRenderTexture.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <mutex>
#include <vector>

namespace {

constexpr float CAMERA_PICK_RADIUS_PX = 8.0f;

bool projectToScreen(const PhVector3f &point, const PhMatrix4f &viewProjection,
                     float viewportWidth, float viewportHeight,
                     PhVector2f &screen) {
  const PhVector4f clip(viewProjection *
                        PhVector4f(point.x(), point.y(), point.z(), 1.0f));
  if (clip.w() <= 1e-6f)
    return false;

  const float ndcZ = clip.z() / clip.w();
  if (ndcZ < 0.0f || ndcZ > 1.0f)
    return false;

  const float ndcX = clip.x() / clip.w();
  const float ndcY = clip.y() / clip.w();
  screen = {(ndcX * 0.5f + 0.5f) * viewportWidth,
            (0.5f - ndcY * 0.5f) * viewportHeight};
  return true;
}

float cameraVisualizationHitDistance(const PhCameraVisualization &visualization,
                                     const PhVector2f &cursor,
                                     const PhMatrix4f &viewProjection,
                                     float viewportWidth, float viewportHeight,
                                     const PhVector3f &rayOrigin,
                                     const PhVector3f &rayDirection) {
  float bestT = -1.0f;
  const float radiusSquared = CAMERA_PICK_RADIUS_PX * CAMERA_PICK_RADIUS_PX;

  auto testSegment = [&](const PhVector3f &a, const PhVector3f &b) {
    PhVector2f screenA;
    PhVector2f screenB;
    if (!projectToScreen(a, viewProjection, viewportWidth, viewportHeight,
                         screenA) ||
        !projectToScreen(b, viewProjection, viewportWidth, viewportHeight,
                         screenB))
      return;

    const PhVector2f delta = screenB - screenA;
    const float lengthSquared = delta.squaredNorm();
    const float u =
        lengthSquared > 1e-6f
            ? std::clamp((cursor - screenA).dot(delta) / lengthSquared, 0.0f,
                         1.0f)
            : 0.0f;
    const PhVector2f closest = screenA + delta * u;
    if ((cursor - closest).squaredNorm() > radiusSquared)
      return;

    const PhVector3f worldPoint = a + (b - a) * u;
    const float t = (worldPoint - rayOrigin).dot(rayDirection);
    if (t > 0.0f && (bestT < 0.0f || t < bestT))
      bestT = t;
  };

  for (size_t i = 0; i < visualization.corners.size(); ++i) {
    testSegment(visualization.origin, visualization.corners[i]);
    testSegment(visualization.corners[i],
                visualization.corners[(i + 1) % visualization.corners.size()]);
  }

  for (size_t i = 0; i < visualization.marker.size(); ++i)
    testSegment(visualization.marker[i],
                visualization.marker[(i + 1) % visualization.marker.size()]);

  PhVector2f markerScreen[3];
  bool markerVisible = true;
  for (size_t i = 0; i < visualization.marker.size(); ++i)
    markerVisible &=
        projectToScreen(visualization.marker[i], viewProjection, viewportWidth,
                        viewportHeight, markerScreen[i]);

  if (markerVisible) {
    const PhVector2f v0 = markerScreen[1] - markerScreen[0];
    const PhVector2f v1 = markerScreen[2] - markerScreen[0];
    const PhVector2f v2 = cursor - markerScreen[0];
    const float denominator = v0.x() * v1.y() - v1.x() * v0.y();
    if (std::abs(denominator) > 1e-6f) {
      const float u = (v2.x() * v1.y() - v1.x() * v2.y()) / denominator;
      const float v = (v0.x() * v2.y() - v2.x() * v0.y()) / denominator;
      if (u >= 0.0f && v >= 0.0f && u + v <= 1.0f) {
        const PhVector3f worldPoint =
            visualization.marker[0] +
            (visualization.marker[1] - visualization.marker[0]) * u +
            (visualization.marker[2] - visualization.marker[0]) * v;
        const float t = (worldPoint - rayOrigin).dot(rayDirection);
        if (t > 0.0f && (bestT < 0.0f || t < bestT))
          bestT = t;
      }
    }
  }

  return bestT;
}

// Möller–Trumbore over the mesh in its own local space. Returns the nearest
// positive hit distance along (origin, dir), or -1 if the ray misses. `dir` is
// the local (un-normalized) ray direction, so the returned t matches the world
// ray's t and stays comparable across nodes.
float raycastMeshLocal(const PhMesh3d &mesh, const PhVector3f &origin,
                       const PhVector3f &dir) {
  const uint8_t *vbytes = mesh.getVertexData().data();
  const uint8_t *ibytes = mesh.getIndexData().data();
  if (!vbytes || !ibytes)
    return -1.0f;

  const size_t vstride = sizeof(PhMesh3d::Vertex);
  const uint32_t vcount = mesh.getVertexCount();
  const uint32_t icount = mesh.getIndexCount();
  const uint32_t *indices = reinterpret_cast<const uint32_t *>(ibytes);
  auto pos = [&](uint32_t idx) -> PhVector3f {
    return reinterpret_cast<const PhMesh3d::Vertex *>(vbytes + idx * vstride)
        ->position;
  };

  constexpr float eps = 1e-7f;
  float best = -1.0f;
  auto testTri = [&](uint32_t i0, uint32_t i1, uint32_t i2) {
    if (i0 >= vcount || i1 >= vcount || i2 >= vcount)
      return;
    const PhVector3f v0 = pos(i0);
    const PhVector3f e1 = pos(i1) - v0;
    const PhVector3f e2 = pos(i2) - v0;
    const PhVector3f p = dir.cross(e2);
    const float det = e1.dot(p);
    if (std::abs(det) < eps)
      return;
    const float inv = 1.0f / det;
    const PhVector3f tv = origin - v0;
    const float u = tv.dot(p) * inv;
    if (u < 0.0f || u > 1.0f)
      return;
    const PhVector3f q = tv.cross(e1);
    const float v = dir.dot(q) * inv;
    if (v < 0.0f || u + v > 1.0f)
      return;
    const float t = e2.dot(q) * inv;
    if (t > eps && (best < 0.0f || t < best))
      best = t;
  };

  // Sub-mesh index ranges are relative to each sub-mesh's vertexOffset (the GPU
  // adds it at draw time), so mirror that here. No sub-meshes => flat range.
  const auto &subs = mesh.getSubMeshes();
  if (subs.empty()) {
    for (uint32_t i = 0; i + 2 < icount; i += 3)
      testTri(indices[i], indices[i + 1], indices[i + 2]);
  } else {
    for (const auto &s : subs) {
      const uint32_t off = static_cast<uint32_t>(s.vertexOffset);
      for (uint32_t k = 0; k + 2 < s.indexCount; k += 3) {
        const uint32_t base = s.firstIndex + k;
        if (base + 2 >= icount)
          break;
        testTri(off + indices[base], off + indices[base + 1],
                off + indices[base + 2]);
      }
    }
  }
  return best;
}

} // namespace

struct PhScene3d::Impl {
  std::unique_ptr<PhNode3d> rootNode;
  PhCameraComponent3d *runtimeCamera = nullptr;
  std::vector<PhLightComponent3d *> lights;

  PhColor clearColor = PhColor(0.2f, 0.2f, 0.2f, 1.0f);
  PhColor ambientLight = PhColor(0.1f, 0.1f, 0.1f, 1.0f);

  PhEditorOverlayRenderer overlayRenderer;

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

void PhScene3d::setRuntimeCamera(PhCameraComponent3d *camera) {
  if (camera) {
    auto *node = camera->getNode();
    if (!node || node->getScene() != this ||
        node->hasFlag(PhNodeFlag::EditorOnly) ||
        camera->hasFlag(PhComponentFlag::EditorOnly)) {
      return;
    }
  }
  _impl->runtimeCamera = camera;
}
PhCameraComponent3d *PhScene3d::getRuntimeCamera() {
  return _impl->runtimeCamera;
}
const PhCameraComponent3d *PhScene3d::getRuntimeCamera() const {
  return _impl->runtimeCamera;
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
  if (_impl->runtimeCamera)
    renderScene(commandBuffer, *_impl->runtimeCamera,
                PhScene3dRenderMode::Runtime);
}

void PhScene3d::onSceneRender(PhGpuCommandBuffer &commandBuffer) {
  renderScene(commandBuffer);
}

void PhScene3d::renderScene(PhGpuCommandBuffer &commandBuffer,
                            PhCameraComponent3d &camera,
                            PhScene3dRenderMode mode, uint32_t viewportWidth,
                            uint32_t viewportHeight,
                            const PhNode3d *selectedNode) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);

  PhMatrix4f viewProjection = camera.getViewProjectionMatrix();
  PhMatrix4f viewInv = camera.getViewMatrix().inverse();
  PhVector3f cameraPos(viewInv(0, 3), viewInv(1, 3), viewInv(2, 3));

  renderNode(getRootNode(), commandBuffer, viewProjection, cameraPos, mode);

  if (mode == PhScene3dRenderMode::Editor)
    renderEditorItems(commandBuffer, camera, viewProjection, cameraPos,
                      viewportWidth, viewportHeight, selectedNode);
}

void PhScene3d::renderEditorItems(PhGpuCommandBuffer &commandBuffer,
                                  PhCameraComponent3d &camera,
                                  const PhMatrix4f &viewProjection,
                                  const PhVector3f &cameraPosition,
                                  uint32_t viewportWidth,
                                  uint32_t viewportHeight,
                                  const PhNode3d *selectedNode) {
  if (_impl->rootNode) {
    auto *gizmo = _impl->rootNode->getComponentInChildren<PhGizmoComponent3d>();
    if (gizmo)
      gizmo->render(commandBuffer, viewProjection, cameraPosition,
                    static_cast<float>(viewportWidth),
                    static_cast<float>(viewportHeight));
  }

  _impl->overlayRenderer.render(commandBuffer, viewProjection, cameraPosition,
                                static_cast<float>(viewportWidth),
                                static_cast<float>(viewportHeight),
                                getRootNode(), &camera, selectedNode);
}

void PhScene3d::collectTargetCameras(PhNode3d *node,
                                     std::vector<PhCameraComponent3d *> &out) {
  if (!node || !node->isActiveInHierarchy() ||
      node->hasFlag(PhNodeFlag::EditorOnly))
    return;
  for (auto *cam : node->getComponents<PhCameraComponent3d>())
    if (cam && cam->isEnabled() && !cam->hasFlag(PhComponentFlag::EditorOnly) &&
        cam->getTargetTexture())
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
    PhMatrix4f viewProjection = cam->getViewProjectionMatrix();
    PhMatrix4f viewInv = cam->getViewMatrix().inverse();
    PhVector3f cameraPos(viewInv(0, 3), viewInv(1, 3), viewInv(2, 3));
    renderNode(getRootNode(), commandBuffer, viewProjection, cameraPos,
               PhScene3dRenderMode::Runtime);
    commandBuffer.endRenderPass();
  }
}

void PhScene3d::renderNode(PhNode3d *node, PhGpuCommandBuffer &commandBuffer,
                           const PhMatrix4f &viewProjection,
                           const PhVector3f &cameraPosition,
                           PhScene3dRenderMode mode) {
  if (!node || !node->isActiveInHierarchy())
    return;
  if (mode == PhScene3dRenderMode::Runtime &&
      node->hasFlag(PhNodeFlag::EditorOnly))
    return;

  for (auto *c : node->getAllComponents())
    if (c && c->isEnabled() &&
        (mode == PhScene3dRenderMode::Editor ||
         !c->hasFlag(PhComponentFlag::EditorOnly)))
      c->render3d(commandBuffer, viewProjection, cameraPosition);

  for (size_t i = 0; i < node->getChildCount(); ++i)
    renderNode(node->getChild(i), commandBuffer, viewProjection, cameraPosition,
               mode);
}

PhNode3d *PhScene3d::pickNode(float screenX, float screenY,
                              const PhCameraComponent3d &camera,
                              uint32_t viewportWidth, uint32_t viewportHeight,
                              uint32_t excludeFlags) {
  const float w = static_cast<float>(viewportWidth);
  const float h = static_cast<float>(viewportHeight);
  if (w <= 0.0f || h <= 0.0f)
    return nullptr;

  // Screen pixel -> world ray (same unprojection the gizmo uses).
  const float ndcX = 2.0f * screenX / w - 1.0f;
  const float ndcY = 1.0f - 2.0f * screenY / h;
  const PhMatrix4f invVP = camera.getViewProjectionMatrix().inverse();
  auto unproject = [&](float z) -> PhVector3f {
    auto hv = invVP * PhVector4f(ndcX, ndcY, z, 1.0f);
    const float iw = hv(3);
    return PhVector3f(hv(0) / iw, hv(1) / iw, hv(2) / iw);
  };
  const PhVector3f rayO = unproject(0.0f);
  const PhVector3f rayD = (unproject(1.0f) - rayO).normalized();

  PhNode3d *best = nullptr;
  float bestT = std::numeric_limits<float>::max();
  PhNode3d *bestCamera = nullptr;
  float bestCameraT = std::numeric_limits<float>::max();
  const PhVector2f cursor{screenX, screenY};
  const PhMatrix4f viewProjection = camera.getViewProjectionMatrix();

  std::function<void(PhNode3d *)> walk = [&](PhNode3d *node) {
    if (!node || !node->isActiveInHierarchy())
      return;
    if ((node->getFlags() & excludeFlags) == 0) {
      for (auto *nodeCamera : node->getComponents<PhCameraComponent3d>()) {
        if (!nodeCamera || nodeCamera == &camera || !nodeCamera->isEnabled())
          continue;
        PhCameraVisualization visualization;
        if (!phBuildCameraVisualization(*nodeCamera, visualization))
          continue;
        const float t = cameraVisualizationHitDistance(
            visualization, cursor, viewProjection, w, h, rayO, rayD);
        if (t >= 0.0f && t < bestCameraT) {
          bestCameraT = t;
          bestCamera = node;
        }
      }

      for (auto *mr : node->getComponents<PhMeshRendererComponent3d>()) {
        if (!mr || !mr->isEnabled() || mr->hasFlag(PhComponentFlag::EditorOnly))
          continue;
        PhMesh3d *mesh = mr->getMesh().get();
        if (!mesh)
          continue;
        const PhAABB &bounds = mesh->getLocalBounds();
        if (!bounds.isValid())
          continue;

        // Transform the ray into the node's local space (transform the ray once
        // rather than every triangle). Direction is left un-normalized so t is
        // preserved across the transform and comparable between nodes.
        const PhMatrix4f invWorld = node->getWorldMatrix().inverse();
        auto toLocal = [&](const PhVector3f &v, float wc) -> PhVector3f {
          auto r = invWorld * PhVector4f(v.x(), v.y(), v.z(), wc);
          return PhVector3f(r(0), r(1), r(2));
        };
        const PhVector3f lo = toLocal(rayO, 1.0f);
        const PhVector3f ld = toLocal(rayD, 0.0f);

        float tAabb;
        if (!bounds.intersectRay(lo, ld, tAabb) || tAabb > bestT)
          continue;
        const float t = raycastMeshLocal(*mesh, lo, ld);
        if (t >= 0.0f && t < bestT) {
          bestT = t;
          best = node;
        }
      }
    }
    for (size_t i = 0; i < node->getChildCount(); ++i)
      walk(node->getChild(i));
  };
  walk(getRootNode());

  // Camera and mesh hit distances are both world-space ray parameters, so pick
  // whichever is nearer: a camera gizmo hidden behind a model must not win.
  if (bestCamera && (!best || bestCameraT <= bestT))
    return bestCamera;
  return best;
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
