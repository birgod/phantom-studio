#include "scene/3d/PhEditorOverlayRenderer.hpp"

#include "render/PhPrimitiveBatch.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"

#include <algorithm>
#include <cmath>

// ---------------------------------------------------------------------------
// Generic editor gizmo driver.
//
// The scene tree is traversed type-agnostically: every active, enabled
// component gets a chance to append its editor visualization to the shared
// batch via PhComponent3d::renderGizmo. Camera/light/plugin-specific drawing
// lives in the components themselves, not here.
// ---------------------------------------------------------------------------

// Selected objects mark their origin with a dot, drawn over everything so it
// stays readable inside the mesh it belongs to (as Blender does). Orange as the
// selection is, ringed so it reads on any background.
static constexpr float kOriginDotPx = 5.0f;
static constexpr float kOriginRingPx = 8.0f;
static const PhColor kOriginDotColor{1.0f, 0.6f, 0.1f, 1.0f};
static const PhColor kOriginRingColor{0.0f, 0.0f, 0.0f, 0.75f};

struct PhEditorOverlayRenderer::Impl {
  PhPrimitiveBatch batch;
  PhPrimitiveBatch originBatch;
};

PhEditorOverlayRenderer::PhEditorOverlayRenderer()
    : _impl(std::make_unique<Impl>()) {
  // Gizmos render as normal geometry so they are occluded by models in front of
  // them rather than drawn as an always-on-top overlay.
  _impl->batch.setDepthTest(true);
  // Draws in the overlay pass, onto the single-sampled display image.
  _impl->batch.setSampleCount(PhGpuSampleCount::Count1);
  _impl->originBatch.setDepthTest(false);
  _impl->originBatch.setSampleCount(PhGpuSampleCount::Count1);
}
PhEditorOverlayRenderer::~PhEditorOverlayRenderer() = default;

static void collectGizmos(PhNode3d *node, const PhEditorDrawContext &base,
                          const PhCameraComponent3d *viewCamera,
                          std::span<PhNode3d *const> selectedNodes,
                          PhPrimitiveBatch &batch) {
  if (!node || !node->isActiveInHierarchy())
    return;

  PhEditorDrawContext ctx = base;
  ctx.selected = std::ranges::find(selectedNodes, node) != selectedNodes.end();
  for (auto *c : node->getAllComponents()) {
    if (!c || !c->isEnabled() || c == viewCamera)
      continue;
    c->renderGizmo(ctx);
  }

  for (size_t i = 0; i < node->getChildCount(); ++i)
    collectGizmos(node->getChild(i), base, viewCamera, selectedNodes, batch);
}

void PhEditorOverlayRenderer::render(PhGpuCommandBuffer &cb,
                                     const PhMatrix4f &viewProjection,
                                     const PhVector3f &camPos,
                                     float viewportWidth, float viewportHeight,
                                     PhNode3d *root,
                                     const PhCameraComponent3d *viewCamera,
                                     std::span<PhNode3d *const> selectedNodes) {
  if (!root || viewportWidth <= 0 || viewportHeight <= 0)
    return;

  auto &batch = _impl->batch;
  batch.clear();

  PhEditorDrawContext base{batch,         viewProjection, camPos,
                           viewportWidth, viewportHeight, false};
  if (viewCamera) {
    if (auto *cameraNode = viewCamera->getNode()) {
      base.cameraRight = cameraNode->transform().right();
      base.cameraUp = cameraNode->transform().up();
    }
    const PhMatrix4f projection = viewCamera->getProjectionMatrix();
    base.projectionYScale = std::abs(projection(1, 1));
    base.orthographic = viewCamera->getProjectionType() ==
                        PhCameraComponent3d::ProjectionType::Orthographic;
  }
  collectGizmos(root, base, viewCamera, selectedNodes, batch);
  batch.flush(cb, viewProjection, viewportWidth, viewportHeight);

  auto &origins = _impl->originBatch;
  origins.clear();
  for (const PhNode3d *node : selectedNodes) {
    if (!node || !node->isActiveInHierarchy())
      continue;
    const PhMatrix4f world = node->getWorldMatrix();
    const PhVector3f origin(world(0, 3), world(1, 3), world(2, 3));
    origins.addPoint(origin, kOriginRingPx, kOriginRingColor);
    origins.addPoint(origin, kOriginDotPx, kOriginDotColor);
  }
  origins.flush(cb, viewProjection, viewportWidth, viewportHeight);
}

void PhEditorOverlayRenderer::invalidate() {
  _impl->batch.invalidate();
  _impl->originBatch.invalidate();
}
