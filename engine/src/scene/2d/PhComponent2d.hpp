#pragma once

#include "PhApi.hpp"
#include "PhMatrix.hpp"
#include "PhSceneObject.hpp"
#include "PhVector.hpp"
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

  // Editor overlays (gizmo, warp handles, guides, ...) draw on top of the scene
  // after all canvases, with the scene world→clip projection. Never part of the
  // picture that leaves the machine -- that is render2d.
  virtual void renderOverlay(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) {}

  // Whether this overlay belongs to the scene rather than to whatever is
  // selected. The editors (gizmo, warp handles) are attached to the selected
  // node and register themselves as priority handlers, so they answer false;
  // an authored aid like a guide is part of the document and has to be drawn
  // whenever the scene is shown, whether or not anyone clicked it.
  virtual bool drawsSceneOverlay() const { return false; }

  // Whether this component shows live streaming content (video / webcam), so
  // the owning scene must keep redrawing even while stopped.
  virtual bool hasLiveContent() const { return false; }

  // The size this component wants its node to be, asked once when it is added
  // to a node nobody has sized yet. Zero means "no opinion", which is what
  // almost every component says.
  //
  // A suggestion, never a correction: a size that has been chosen -- by an
  // author, a drag, or a restored scene -- is never overwritten, so this can
  // be opinionated without being in the way.
  virtual PhVector2f preferredNodeSize() const { return {0.0f, 0.0f}; }
};
