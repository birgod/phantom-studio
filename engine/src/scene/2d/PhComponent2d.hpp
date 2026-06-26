#pragma once

#include "PhApi.hpp"
#include "PhMatrix.hpp"
#include "PhSceneObject.hpp"
#include <memory>

class PhNode2d;
class PhGpuCommandBuffer;

class PH_API PhComponent2d : public PhSceneObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhComponent2d();
  ~PhComponent2d() override;

  PhComponent2d(const PhComponent2d &) = delete;
  PhComponent2d &operator=(const PhComponent2d &) = delete;
  PhComponent2d(PhComponent2d &&) = delete;
  PhComponent2d &operator=(PhComponent2d &&) = delete;

  PhNode2d *getNode() const;
  virtual void setNode(PhNode2d *node);

  bool isLockedInHierarchy() const override;

  void setFlag(PhComponentFlag flag, bool enabled = true);
  bool hasFlag(PhComponentFlag flag) const;

  // Drawable components (sprite, text, ...) override these. The scene drives
  // every component through this interface, so it needs no per-type knowledge.
  virtual void render2d(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) {}
  virtual void updateTextures() {}

  // Editor overlays (gizmo, warp handles, ...) draw on top of the scene after
  // all canvases. Called for every registered priority event handler with the
  // scene world→clip projection.
  virtual void renderOverlay(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) {}

  // Whether this component shows live streaming content (video / webcam), so
  // the owning scene must keep redrawing even while stopped.
  virtual bool hasLiveContent() const { return false; }
};
