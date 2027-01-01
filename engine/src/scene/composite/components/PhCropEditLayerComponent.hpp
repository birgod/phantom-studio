#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhShapeEditLayerComponent.hpp"

#include <memory>

class PhCroppableLayer;
class PhGpuCommandBuffer;
class PhTextureProvider2d;

// The viewport's crop tool: crops the picture of a sibling PhCroppableLayer
// source the way a slide editor does. The node is the crop window; the whole
// picture is shown faintly around it, and the window's eight handles move its
// edges.
//
// **The picture stays where it is on screen.** Moving an edge trims the picture
// and moves and resizes the node to match, so what is left keeps its place and
// its scale -- a crop is never a stretch. Dragging inside the picture instead
// slides it under the window, which stays put.
//
// Each drag is one undo step (the crop, the size and the position together).
// The handles are this editor's control points, which is what it takes from
// PhShapeEditLayerComponent: the [0,1]-local frame and hit testing are the
// same.
class PH_API PhCropEditLayerComponent : public PhShapeEditLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCropEditLayerComponent();
  ~PhCropEditLayerComponent() override;

  PhCropEditLayerComponent(const PhCropEditLayerComponent &) = delete;
  PhCropEditLayerComponent &
  operator=(const PhCropEditLayerComponent &) = delete;

  bool hasTarget() const override;
  bool isDragging() const override;
  bool hasSelection() const override { return false; }
  PhCursorShape desiredCursor() const override;
  size_t highlighted() const override;
  // The window's edges are dragged, not nudged.
  void nudgeSelection(float, float) override {}

  void renderOverlay(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;

protected:
  void onStop() override;

  // The handles, in the node's [0,1] local frame: corners and edge middles,
  // clockwise from the top-left (local y is up, so the top is y = 1).
  std::vector<PhVector2f> controlPoints() const override;
  void selectPoints(std::vector<int>, bool) override {}
  bool onMouseButton(const PhMouseButtonEvent &event) override;
  bool onMouseMove(const PhMouseMoveEvent &event) override;

private:
  // The source being cropped and the component that holds it (the same
  // object, as the two interfaces it is reached through), or null.
  PhLayerComponent *targetComponent() const;
  PhCroppableLayer *croppable() const;
  PhTextureProvider2d *textureProvider() const;
};
