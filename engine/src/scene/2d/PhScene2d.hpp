#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhMatrix.hpp"
#include "PhScene.hpp"
#include "PhVector.hpp"
#include <memory>
#include <vector>

class PhNode2d;
class PhComponent2d;
class PhGpuCommandBuffer;
class PhGpuTexture;
class PhGpuSampler;

class PH_API PhScene2d : public PhScene {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScene2d();
  ~PhScene2d() override;

  PhScene2d(const PhScene2d &) = delete;
  PhScene2d &operator=(const PhScene2d &) = delete;
  PhScene2d(PhScene2d &&) = delete;
  PhScene2d &operator=(PhScene2d &&) = delete;

  void setCanvasSize(int width, int height);
  int getCanvasWidth() const;
  int getCanvasHeight() const;

  void setClearColor(const PhColor &color);
  PhColor getClearColor() const;

  PhNode2d *getRootNode();
  const PhNode2d *getRootNode() const;

  void updateTextures();
  bool hasLiveContent() const override;

  // Canvas GPU texture (Sampler | ColorTarget). Created lazily, recreated on
  // resize.
  bool ensureCanvasGpu();
  PhGpuTexture *getCanvasGpuTexture() const;
  PhGpuSampler *getCanvasGpuSampler() const;

  // Viewport-space ortho: maps canvas coords → NDC accounting for zoom/pan.
  PhMatrix4f computeOrtho() const;

  // Render sprites into the owned canvas GPU texture (transparent clear).
  bool renderToCanvas(PhGpuCommandBuffer &cb);

  // Render gizmo/tool overlays into the current render pass (no canvas clip).
  void renderOverlays(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho);

  // Render sprites into the current render pass with the given ortho.
  void renderSprites(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho);

  // Legacy: sprites + overlays in one pass (used by onSceneRender).
  void renderScene(PhGpuCommandBuffer &commandBuffer);

  // Synchronous dispatch: priority handlers first, then tree traversal.
  bool dispatchEvent(const PhEvent &event) override;
  void addPriorityEventHandler(PhComponent2d *handler);
  void removePriorityEventHandler(PhComponent2d *handler);

  // Picking: nodes whose bounds contain the canvas-space point, topmost
  // (draw stacking order) first. Nodes carrying any excludeFlags bit are
  // skipped; hidden/inactive nodes never hit.
  PhNode2d *pickNode(const PhVector2f &canvasPos,
                     uint32_t excludeFlags = 0) const;
  std::vector<PhNode2d *> pickAllNodes(const PhVector2f &canvasPos,
                                       uint32_t excludeFlags = 0) const;

  // Hover-highlighted node (maintained by the editor view; rendered as a
  // viewport overlay outline). Cleared automatically when the node goes away.
  void setHoverNode(PhNode2d *node);
  PhNode2d *getHoverNode() const;

  // Fit the canvas into the viewport at the given coverage (e.g. 0.9 =
  // canvas spans 90% of the viewport), centered.
  void fitViewToCanvas(float coverage = 0.9f);

  // Viewport transform state (maintained by PhCanvasControllerComponent2d).
  void setViewZoom(float zoom);
  float getViewZoom() const;
  void setViewOffset(float x, float y);
  float getViewOffsetX() const;
  float getViewOffsetY() const;
  void setViewportSize(int w, int h);
  int getViewportWidth() const;
  int getViewportHeight() const;

  void removeNodeSafe(PhNode2d *node);
  void flushPendingDeletions() override;
  std::vector<PhObject *> collectObjects() const override;

protected:
  void onSceneLoad() override;
  void onSceneUnload() override;
  void onSceneStart() override;
  void onSceneStop() override;
  void onSceneUpdate(double deltaTime) override;
  void onSceneEvent(const PhEvent &event) override;
  void onSceneRender(PhGpuCommandBuffer &commandBuffer) override;

private:
  // Flatten the subtree into back-to-front draw order: each node is emitted
  // before its children (children render on top), and siblings draw in
  // hierarchy order (topmost in front).
  void collectRenderNodes(PhNode2d *parent, std::vector<PhNode2d *> &out) const;
};
