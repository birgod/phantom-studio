#pragma once

#include "PhApi.hpp"
#include "PhMatrix.hpp"
#include "PhSceneObject.hpp"
#include "PhVector.hpp"
#include <memory>

class PhLayer;
class PhGpuCommandBuffer;

class PH_API PhLayerComponent : public PhSceneObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLayerComponent();
  ~PhLayerComponent() override;

  PhLayerComponent(const PhLayerComponent &) = delete;
  PhLayerComponent &operator=(const PhLayerComponent &) = delete;
  PhLayerComponent(PhLayerComponent &&) = delete;
  PhLayerComponent &operator=(PhLayerComponent &&) = delete;

  PhLayer *getLayer() const;
  virtual void setLayer(PhLayer *node);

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

  // --- Children -------------------------------------------------------------

  // Whether `child` of this component's node takes part in the scene. A
  // switcher shows one child of many; everything else shows all of them. A
  // child that is not shown is inactive in hierarchy -- not drawn, not
  // updated, its content paused -- exactly as if its own `active` were off.
  //
  // Whoever changes the answer calls PhLayer::refreshActivity() on the node.
  virtual bool showsChild(const PhLayer & /*child*/) const { return true; }

  // Whether this component draws its node's children itself right now, into a
  // pass of its own. Whatever draws the node then stops there rather than
  // descending (a canvas does the same for a canvas inside it).
  virtual bool drawsChildren() const { return false; }

  // Draw what has to exist before the pass that shows it. Called for the
  // components of every node about to be drawn, before that pass opens -- a
  // render pass cannot be opened inside another.
  virtual void renderOffscreen2d(PhGpuCommandBuffer & /*cb*/) {}

  // --- Activity -------------------------------------------------------------

  // The component started or stopped taking part in the scene: its node's
  // `active`, an ancestor's, a switcher choosing another child, or its own
  // `enabled`. Content with a clock of its own (a movie) pauses here rather
  // than playing on unseen. A component is told only of changes; until then
  // it may assume it is active.
  virtual void onActiveInHierarchyChanged(bool /*active*/) {}

  // Whether this component takes part: enabled, and its node is active in
  // hierarchy as last told (`nodeActive`). Tells onActiveInHierarchyChanged
  // when the answer changes. Driven by the node and by `enabled`.
  void noteActivity(bool nodeActive);

  // Start over: whatever this plays over time goes back to its beginning.
  // Asked by whoever shows it anew -- a switcher selecting a branch.
  virtual void onRewind() {}

  // The size this component wants its node to be, asked once when it is added
  // to a node nobody has sized yet. Zero means "no opinion", which is what
  // almost every component says.
  //
  // A suggestion, never a correction: a size that has been chosen -- by an
  // author, a drag, or a restored scene -- is never overwritten, so this can
  // be opinionated without being in the way.
  virtual PhVector2f preferredLayerSize() const { return {0.0f, 0.0f}; }

protected:
  void onEnabledChanged(bool enabled) override;
};
