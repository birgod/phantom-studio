#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhEditorOverlayRenderer.hpp"
#include "PhMatrix.hpp"
#include "PhScene.hpp"
#include "PhVector.hpp"
#include <memory>
#include <vector>

class PhNode3d;
class PhCameraComponent3d;
class PhLightComponent3d;
class PhGpuCommandBuffer;
class PhComponent3d;

class PH_API PhScene3d : public PhScene {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScene3d();
  ~PhScene3d() override;

  PhScene3d(const PhScene3d &) = delete;
  PhScene3d &operator=(const PhScene3d &) = delete;
  PhScene3d(PhScene3d &&) = delete;
  PhScene3d &operator=(PhScene3d &&) = delete;

  void setActiveCamera(PhCameraComponent3d *camera);
  PhCameraComponent3d *getActiveCamera();
  const PhCameraComponent3d *getActiveCamera() const;

  void addLight(PhLightComponent3d *light);
  void removeLight(PhLightComponent3d *light);
  std::vector<PhLightComponent3d *> getLights() const;

  void setClearColor(const PhColor &color);
  PhColor getClearColor() const;

  void setAmbientLight(const PhColor &color);
  PhColor getAmbientLight() const;

  PhNode3d *getRootNode();
  const PhNode3d *getRootNode() const;

  void renderScene(PhGpuCommandBuffer &commandBuffer);

  // Render all cameras that have a target texture into their textures.
  // Must be called outside any active render pass (it opens its own passes).
  void renderTargetTextures(PhGpuCommandBuffer &commandBuffer);

  // Synchronously dispatch event through the scene node tree.
  // Phase 1: priority handlers (registered via addPriorityEventHandler) are
  // tried first in registration order. If one consumes the event (returns true)
  // dispatch stops and the result is true.
  // Phase 2: normal depth-first traversal of the root node tree.
  bool dispatchEvent(const PhEvent &event) override;

  // Register a component to receive events before the normal tree traversal.
  // Useful for editor-only components (gizmo) that need guaranteed priority.
  void addPriorityEventHandler(PhComponent3d *handler);
  void removePriorityEventHandler(PhComponent3d *handler);

  uint32_t getViewportWidth() const;
  uint32_t getViewportHeight() const;

  void setEditorOverlaysEnabled(bool enabled);
  bool isEditorOverlaysEnabled() const;

  // Nodes highlighted with a selection outline (editor only). The outline
  // covers each node's mesh renderers and those of its descendants.
  void setSelectedNodes(std::vector<PhNode3d *> nodes);
  const std::vector<PhNode3d *> &getSelectedNodes() const;

  // Ray-pick the nearest mesh node under a viewport pixel (origin top-left,
  // logical pixels matching the gizmo/event convention). Broad-phase by each
  // mesh's local AABB, then a triangle test, with the ray transformed into each
  // node's local space. Nodes carrying any bit in `excludeFlags` are skipped.
  // Returns null on empty space. Headless-safe (no GPU).
  PhNode3d *pickNode(float screenX, float screenY, uint32_t excludeFlags = 0);

  void removeNodeSafe(PhNode3d *node);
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
  void renderNode(PhNode3d *node, PhGpuCommandBuffer &commandBuffer,
                  const PhMatrix4f &viewProjection,
                  const PhVector3f &cameraPosition);

  // Render scene geometry from a camera's point of view (no gizmo/overlays).
  void renderFromCamera(PhGpuCommandBuffer &commandBuffer,
                        PhCameraComponent3d &camera);

  // Collect all cameras with a target texture from the node tree.
  void collectTargetCameras(PhNode3d *node,
                            std::vector<PhCameraComponent3d *> &out);
};
