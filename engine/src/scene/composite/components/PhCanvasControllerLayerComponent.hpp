#pragma once

#include "event/PhEvent.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <memory>

// Pan / zoom controller for the 2D canvas viewport.
// Attach to the scene's root node so it receives events from tree traversal.
// Updates PhSceneComposite's viewZoom and viewOffset.
//
// Controls:
//   Middle mouse drag / Alt+Left drag → pan
//   Touchpad two-finger scroll         → pan
//   Touchpad pinch / scroll wheel      → zoom (pivot at viewport center)
class PH_API PhCanvasControllerLayerComponent : public PhLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCanvasControllerLayerComponent();
  ~PhCanvasControllerLayerComponent() override;

  PhCanvasControllerLayerComponent(const PhCanvasControllerLayerComponent &) =
      delete;
  PhCanvasControllerLayerComponent &
  operator=(const PhCanvasControllerLayerComponent &) = delete;

  // Drop the mouse drag in progress, as its release would. For a release that
  // never comes: the moves after it would go on dragging the canvas.
  void resetDrag();

  // Gestures driven from outside the event stream (the editor's hand and zoom
  // buttons). beginGesture snapshots the view; each *By call then applies the
  // cursor's whole movement since that snapshot, in viewport pixels. Every
  // call starts over from the snapshot, so a caller may drop intermediate
  // positions without changing where the gesture ends.
  void beginGesture();
  // Grab the view: the canvas follows the cursor one to one.
  void panBy(float dxPixels, float dyPixels);
  // Zoom about the viewport centre: up zooms in, down zooms out.
  void zoomBy(float dyPixels);

  bool onEvent(const PhEvent &event) override;

protected:
  void onStop() override;

private:
  bool onMouseButton(const PhMouseButtonEvent &e);
  bool onMouseMove(const PhMouseMoveEvent &e);
  bool onMouseScroll(const PhMouseScrollEvent &e);

  class PhSceneComposite *sceneComposite() const;
};
