#pragma once

#include "event/PhEvent.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"

#include <memory>

// Blender-style orbit/pan/zoom camera controller as a scene component.
// Attach to a PhNode3d that owns a PhCameraComponent3d.
//
// Controls:
//   MMB / Alt+LMB drag                        → orbit around pivot
//   Shift+MMB / Shift+LMB / Shift+Alt+LMB drag → pan
//   Scroll wheel          → dolly zoom
//
// Press events are never consumed (return false) so other components can
// also react. Move events are consumed only while actively dragging.
// Event priority vs. PhTransformGizmoComponent3d is handled by PhScene3d's
// priority handler mechanism — the gizmo is registered there and runs
// before the normal tree traversal that reaches this component.
class PH_API PhCameraControllerComponent3d : public PhComponent3d {
public:
  // Axis-aligned vantage points around the current pivot, at the current orbit
  // distance. Front looks from -Z toward +Z (the coordinate system is Y up /
  // Z forward / X right, left handed, so this is the default editor vantage).
  enum class ViewPreset { Front, Back, Left, Right, Top, Bottom };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCameraControllerComponent3d();
  ~PhCameraControllerComponent3d() override;

  PhCameraControllerComponent3d(const PhCameraControllerComponent3d &) = delete;
  PhCameraControllerComponent3d &
  operator=(const PhCameraControllerComponent3d &) = delete;

  void setTarget(const PhVector3f &pos);

  // Gestures driven from outside the event stream (the editor's axis gizmo and
  // its hand / zoom buttons). beginGesture snapshots the current pose; each
  // *By call then applies the cursor's whole movement since that snapshot, in
  // viewport pixels. Every call starts over from the snapshot, so a caller may
  // drop intermediate positions without changing where the gesture ends.
  void beginGesture();
  // Trackball orbit around the pivot.
  void orbitBy(float dxPixels, float dyPixels);
  // Grab the view: the pivot's plane follows the cursor one to one.
  void panBy(float dxPixels, float dyPixels);
  // Dolly toward the pivot: up zooms in, down zooms out.
  void zoomBy(float dyPixels);
  // Discrete keyboard orbit: rotate the current view by exact angles (degrees),
  // yaw around world up and pitch around the camera's own right axis.
  void orbitStep(float yawDegrees, float pitchDegrees);
  // Current orbit pivot. Lazily initializes the target from the node's
  // position/forward if it has not been set yet, so a freshly attached
  // controller still reports a sensible pivot (used to persist editor views).
  PhVector3f getTarget();

  // Drop the mouse drag in progress, as its release would. For a release that
  // never comes: the moves after it would go on dragging the view.
  void resetDrag();

  // How far the view moves per pixel of drag / notch of scroll. Exposed so the
  // editor can drive them from a user preference; the defaults are what the
  // viewport used before there was one.
  void setOrbitSensitivity(float radiansPerPixel);
  void setZoomSensitivity(float perScrollUnit);
  // Natural scrolling: scroll down zooms in rather than out.
  void setInvertZoom(bool invert);

  // Snap the camera to an axis-aligned vantage, keeping pivot and distance so
  // the framing is preserved across view changes.
  void setViewPreset(ViewPreset preset);

  // Projection facade. The controller owns the switch (not the camera) because
  // an orthographic editor camera has to keep its extents tied to the orbit
  // distance: that is what makes zoom work and what keeps the framing when
  // toggling between the two projections.
  void setProjectionType(PhCameraComponent3d::ProjectionType type);
  PhCameraComponent3d::ProjectionType getProjectionType() const;
  void toggleProjectionType();

  bool onEvent(const PhEvent &event) override;

protected:
  void onStart() override;
  void onStop() override;

private:
  bool onMouseButton(const PhMouseButtonEvent &e);
  bool onMouseMove(const PhMouseMoveEvent &e);
  bool onMouseScroll(const PhMouseScrollEvent &e);
  bool onViewportResize(const PhViewportResizeEvent &e);

  void beginDrag(PhMouseButtonEvent::Button button, uint32_t modifiers, float x,
                 float y);
  void applyDragDelta(float x, float y);
  // Put the pose back to what beginGesture saved.
  void restoreGesture();
  void applyOrbit(float dx, float dy);
  // Core trackball orbit from the saved baseline pose by explicit angles (rad).
  void orbitApply(float yawAngle, float pitchAngle);
  void applyPan(float dx, float dy);
  void applyZoom(float delta);
  // Move along the view axis so the camera sits `distance` from the pivot.
  void setOrbitDistance(float distance);
  // World units one viewport pixel covers at the pivot's depth. The same
  // answer for both projections: the orthographic extents are derived to
  // frame what the perspective camera frames there.
  float worldPerPixel(float distance) const;
  void initTarget();
  void updateAspectRatio();
  // Align the scene's editor grid to a plane (0 = XZ, 1 = XY, 2 = YZ) and mark
  // whether the view is axis-locked (so the grid can pick its density).
  void setGrid(int planeMode, bool axisAligned);
  // Re-derive the projection from the orbit distance, whichever kind it is.
  // Both halves matter and only one applies at a time, so they are always
  // called together: keeping them apart is what let the near plane go stale --
  // it was re-derived on zoom alone, so a restored session opened with the
  // near plane the camera happened to be built with and clipped the foreground
  // until the first scroll.
  void syncProjection();
  // Re-derive the orthographic extents from the orbit distance, the field of
  // view and the aspect ratio. No-op while the camera is perspective.
  void syncOrthographicExtents();
  // Scale the perspective near plane with viewing distance so getting close to
  // small objects doesn't near-clip them (and expose their far side).
  // No-op while the camera is orthographic.
  void updateNearPlane();
  float orbitDistance();
};
