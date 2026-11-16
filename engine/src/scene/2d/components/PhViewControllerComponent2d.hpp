#pragma once

#include "event/PhEvent.hpp"
#include "reflection/PhApi.hpp"
#include "scene/2d/PhComponent2d.hpp"

#include <memory>

class PhScene2d;

// Pan and zoom of the editor's view of a 2D scene (PhScene2d's viewCenter and
// viewScale). Editor-only, on the scene's root, so it hears the view's events.
//
//   Middle drag / Alt or Shift + left drag   pan, the world follows the cursor
//   Touchpad two-finger scroll               pan
//   Wheel / pinch                            zoom about the cursor
class PH_API PhViewControllerComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhViewControllerComponent2d();
  ~PhViewControllerComponent2d() override;

  PhViewControllerComponent2d(const PhViewControllerComponent2d &) = delete;
  PhViewControllerComponent2d &
  operator=(const PhViewControllerComponent2d &) = delete;

  // Gestures driven from outside the event stream (the editor's hand and zoom
  // buttons): beginGesture snapshots the view, and each *By call applies the
  // whole movement since then in view pixels, so dropped positions do not
  // change where a gesture ends.
  void beginGesture();
  void panBy(float dxPixels, float dyPixels);
  // About the middle of the view: up zooms in.
  void zoomBy(float dyPixels);

  bool onEvent(const PhEvent &event) override;

protected:
  void onStop() override;

private:
  PhScene2d *scene() const;
};
