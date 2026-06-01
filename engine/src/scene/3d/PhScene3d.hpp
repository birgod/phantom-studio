#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhEditorOverlayRenderer.hpp"
#include "PhGizmoRenderer.hpp"
#include "PhMatrix.hpp"
#include "PhScene.hpp"
#include "PhVector.hpp"
#include <memory>
#include <vector>

class PhNode3d;
class PhCameraComponent3d;
class PhLightComponent3d;
class PhGpuCommandBuffer;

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

  void setGizmoNode(PhNode3d *node);
  PhNode3d *getGizmoNode() const;

  void setGizmoHighlightAxis(int axis); // -1=none, 0=X, 1=Y, 2=Z
  void setGizmoMode(GizmoMode mode);
  GizmoMode getGizmoMode() const;

  PhGizmoRenderer *getGizmoRenderer();

  void setEditorOverlaysEnabled(bool enabled);
  bool isEditorOverlaysEnabled() const;

  void removeNodeSafe(PhNode3d *node);
  void flushPendingDeletions();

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
};
