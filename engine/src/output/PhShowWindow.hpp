#pragma once

#include "reflection/PhApi.hpp"

#include <memory>

// The window of an application whose scenes say nothing of where they are
// shown: a 3D or 2D scene with a camera, a canvas without an output. Without
// it such an application runs and nobody sees that it does.
//
// It shows the first canvas there is, or else what a camera sees: the one a 3D
// scene is seen through, or the first. Where there is neither it is empty, so
// that the application can still be seen and closed. The picture is fitted
// into the window and can be pointed at as on any output.
//
// Where a Scene Flow plays, it shows what the flow has on
// (PhProgramLayerComponent), with the transitions between its states. It is
// there while the scenes that are on have no output.
//
// For the engine's thread, and gone before the engine is.
class PH_API PhShowWindow {
public:
  // For the scenes open now, and those of a Scene Flow as they come. Null when
  // they need none: one of them has an output that is on and has a target (be
  // it another machine's), none of them is one to look at, or this machine
  // sends nothing out. Null as well when there is no GPU to draw with, which is
  // logged.
  static std::unique_ptr<PhShowWindow> openWhereNoneIs();

  ~PhShowWindow();

  PhShowWindow(const PhShowWindow &) = delete;
  PhShowWindow &operator=(const PhShowWindow &) = delete;

private:
  struct Impl;
  explicit PhShowWindow(std::unique_ptr<Impl> impl);

  std::unique_ptr<Impl> _impl;
};
