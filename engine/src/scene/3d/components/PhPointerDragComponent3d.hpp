#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

// What dragging a node does with it.
enum class PhPointerDragMode {
  Free,  // moves it, as far from the camera as it was
  Plane, // moves it across a plane: over a table, along a wall
  Line,  // moves it along a line: a handle in its slot
  Turn,  // turns it any way about its middle: a globe
  Spin,  // turns it about an axis: a dial, a turntable
};

// Lets a mouse or a finger take hold of a node on the show -- of what it draws
// or of anything below it -- and move or turn it. One holds it at a time.
//
// A rigid body is taken out of the physics' hands for as long as it is held,
// pushing what it meets, and thrown with the speed it had when it is let go.
class PH_API PhPointerDragComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPointerDragComponent3d();
  ~PhPointerDragComponent3d() override;

  PhPointerDragComponent3d(const PhPointerDragComponent3d &) = delete;
  PhPointerDragComponent3d &
  operator=(const PhPointerDragComponent3d &) = delete;

  PhPointerDragMode mode() const;
  void setMode(PhPointerDragMode mode);
  // Across the plane, along the line or about which it spins, as the node
  // above has its directions.
  PhVector3f axis() const;
  void setAxis(const PhVector3f &axis);
  bool usesAxis() const;
  // How long it goes on once let go, slowing down, in seconds; 0 stops at once.
  // A rigid body goes on as the physics has it instead.
  float glide() const;
  void setGlide(float seconds);

  bool isHeld() const;

  void onPointerDown(const PhPointerEvent3d &event) override;
  void onPointerMove(const PhPointerEvent3d &event) override;
  void onPointerUp(const PhPointerEvent3d &event) override;

protected:
  void onUpdate(double deltaTime) override;
  void onStop() override;
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};
