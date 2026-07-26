#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhEvent.hpp"
#include <memory>

// Pan / zoom controller for the 2D canvas viewport.
// Attach to the scene's root node so it receives events from tree traversal.
// Updates PhScene2d's viewZoom and viewOffset.
//
// Controls:
//   Middle mouse drag / Alt+Left drag → pan
//   Touchpad two-finger scroll         → pan
//   Touchpad pinch / scroll wheel      → zoom (pivot at viewport center)
class PH_API PhCanvasControllerComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCanvasControllerComponent2d();
  ~PhCanvasControllerComponent2d() override;

  PhCanvasControllerComponent2d(const PhCanvasControllerComponent2d &) = delete;
  PhCanvasControllerComponent2d &
  operator=(const PhCanvasControllerComponent2d &) = delete;

  void setInputActive(bool active);
  bool isInputActive() const;

  bool onEvent(const PhEvent &event) override;

protected:
  void onStop() override;

private:
  bool onMouseButton(const PhMouseButtonEvent &e);
  bool onMouseMove(const PhMouseMoveEvent &e);
  bool onMouseScroll(const PhMouseScrollEvent &e);

  class PhScene2d *scene2d() const;
};
