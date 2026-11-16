#include "scene/3d/components/PhCameraControllerComponent3d.hpp"

#include "event/PhEvent.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhGridRendererComponent3d.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

// Defaults for the corresponding Impl fields, which the editor may override
// from a preference.
static constexpr float kOrbitSensitivity = 0.005f;
static constexpr float kScrollZoomSensitivity = 0.001f;
static constexpr float kMinDistance = 0.1f;
static constexpr float kMaxDistance = 1000.0f;
// Touchpad 2-finger scroll / pinch. pixelDelta is in device pixels, so these
// are tuned smaller than the wheel/mouse equivalents. Orbit follows the mouse
// sensitivity by this ratio, so one preference moves both.
static constexpr float kTouchpadOrbitRatio = 1.2f;
static constexpr float kTouchpadPanSensitivity = 1.0f;
static constexpr float kPinchZoomSensitivity = 1.0f;
// Zoom by dragging: how much of the distance one pixel is worth, as a multiple
// of the scroll sensitivity, so one preference moves both.
static constexpr float kDragZoomRatio = 5.0f;

enum class DragMode { None, Orbit, Pan };

struct PhCameraControllerComponent3d::Impl {
  bool inputActive = false;

  PhVector3f target;
  bool targetInitialized = false;

  DragMode dragMode = DragMode::None;
  PhMouseButtonEvent::Button dragButton = PhMouseButtonEvent::Button::Other;

  float pressX = 0.0f;
  float pressY = 0.0f;
  PhVector3f savedPos;
  PhQuaternionf savedRot;
  PhVector3f savedTarget;

  int viewW = 1;
  int viewH = 1;

  float orbitSensitivity = kOrbitSensitivity;
  float zoomSensitivity = kScrollZoomSensitivity;
  bool invertZoom = false;

  // True while the view is snapped to an axis preset (grid axis-aligned). Any
  // orbit breaks the alignment and returns the grid to the ground plane.
  bool axisView = false;
  // True when that axis snap also auto-entered orthographic from a perspective
  // view. Only then does the orbit revert to perspective (Blender's "Auto
  // Perspective"). A manually chosen orthographic stays orthographic.
  bool autoOrtho = false;
};

PhCameraControllerComponent3d::PhCameraControllerComponent3d()
    : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhCameraControllerComponent3d::~PhCameraControllerComponent3d() = default;

void PhCameraControllerComponent3d::setTarget(const PhVector3f &pos) {
  _impl->target = pos;
  _impl->targetInitialized = true;
  // The target is what the orbit distance is measured to, so setting it moves
  // the projection with it. This is the path a restored session arrives by.
  syncProjection();
}

PhVector3f PhCameraControllerComponent3d::getTarget() {
  initTarget();
  return _impl->target;
}

void PhCameraControllerComponent3d::beginGesture() {
  auto *node = getNode();
  if (!node)
    return;
  auto &t = node->transform();
  _impl->savedPos = t.position();
  _impl->savedRot = t.rotation();
  initTarget();
  _impl->savedTarget = _impl->target;
}

void PhCameraControllerComponent3d::restoreGesture() {
  auto *node = getNode();
  if (!node)
    return;
  auto &t = node->transform();
  t.setPosition(_impl->savedPos);
  t.setRotation(_impl->savedRot);
  _impl->target = _impl->savedTarget;
}

// The view turns and slides against the cursor: dragging right brings what was
// on the left into view, which is the scene following the hand.
void PhCameraControllerComponent3d::orbitBy(float dxPixels, float dyPixels) {
  restoreGesture();
  applyOrbit(-dxPixels, -dyPixels);
}

void PhCameraControllerComponent3d::panBy(float dxPixels, float dyPixels) {
  restoreGesture();
  applyPan(-dxPixels, -dyPixels);
}

void PhCameraControllerComponent3d::zoomBy(float dyPixels) {
  restoreGesture();
  // Exponential, so equal drags are equal ratios wherever the drag started.
  setOrbitDistance(
      orbitDistance() *
      std::exp(dyPixels * _impl->zoomSensitivity * kDragZoomRatio));
}

void PhCameraControllerComponent3d::setOrbitSensitivity(float radiansPerPixel) {
  if (radiansPerPixel > 0.0f)
    _impl->orbitSensitivity = radiansPerPixel;
}

void PhCameraControllerComponent3d::setZoomSensitivity(float perScrollUnit) {
  if (perScrollUnit > 0.0f)
    _impl->zoomSensitivity = perScrollUnit;
}

void PhCameraControllerComponent3d::setInvertZoom(bool invert) {
  _impl->invertZoom = invert;
}

void PhCameraControllerComponent3d::setInputActive(bool active) {
  _impl->inputActive = active;
  if (!active)
    resetDrag();
}

void PhCameraControllerComponent3d::setViewPreset(ViewPreset preset) {
  auto *node = getNode();
  if (!node)
    return;
  // Auto-perspective only applies when the snap itself entered orthographic; a
  // pre-existing (manual) orthographic must survive the later orbit.
  const bool wasPerspective =
      getProjectionType() == PhCameraComponent3d::ProjectionType::Perspective;
  initTarget();

  // Direction from pivot to camera: the camera ends up on this side looking
  // back at the pivot.
  PhVector3f offset;
  switch (preset) {
  case ViewPreset::Front:
    offset = PhVector3f(0, 0, -1);
    break;
  case ViewPreset::Back:
    offset = PhVector3f(0, 0, 1);
    break;
  case ViewPreset::Right:
    offset = PhVector3f(1, 0, 0);
    break;
  case ViewPreset::Left:
    offset = PhVector3f(-1, 0, 0);
    break;
  case ViewPreset::Top:
    offset = PhVector3f(0, 1, 0);
    break;
  case ViewPreset::Bottom:
    offset = PhVector3f(0, -1, 0);
    break;
  }

  const float distance = orbitDistance();
  auto &t = node->transform();
  t.setPosition(_impl->target + offset * distance);
  // Looking straight down/up is degenerate against a Y up vector; roll the
  // reference up onto Z so the top/bottom views stay level.
  const bool vertical =
      preset == ViewPreset::Top || preset == ViewPreset::Bottom;
  const PhVector3f up =
      vertical ? PhVector3f(0, 0, preset == ViewPreset::Top ? 1.0f : -1.0f)
               : PhVector3f(0, 1, 0);
  t.lookAt(_impl->target, up);

  // Axis presets snap to an orthographic, axis-aligned view with the grid laid
  // in the plane facing the camera (Blender-style). This ortho is "auto": the
  // next orbit reverts to perspective.
  setProjectionType(PhCameraComponent3d::ProjectionType::Orthographic);
  _impl->autoOrtho = wasPerspective;
  _impl->axisView = true;
  const int gridPlane =
      vertical                                                      ? 0  // XZ
      : (preset == ViewPreset::Front || preset == ViewPreset::Back) ? 1  // XY
                                                                    : 2; // YZ
  setGrid(gridPlane, true);

  syncProjection();
}

void PhCameraControllerComponent3d::setGrid(int planeMode, bool axisAligned) {
  auto *node = getNode();
  if (!node)
    return;
  auto *scene = node->getScene();
  if (!scene || scene->getSceneType() != PhScene::SceneType::Scene3D)
    return;
  auto *root = static_cast<PhScene3d *>(scene)->getRootNode();
  if (!root)
    return;
  if (auto *grid = root->getComponentInChildren<PhGridRendererComponent3d>()) {
    grid->setPlane(planeMode);
    grid->setAxisAligned(axisAligned);
  }
}

void PhCameraControllerComponent3d::setProjectionType(
    PhCameraComponent3d::ProjectionType type) {
  auto *node = getNode();
  auto *cam = node ? node->getComponent<PhCameraComponent3d>() : nullptr;
  if (!cam || cam->getProjectionType() == type)
    return;

  // Any projection change other than the auto-ortho set by a preset (which
  // re-sets the flags right after) is a manual choice, so drop the axis-view
  // state and return the grid to the free-view ground plane.
  _impl->autoOrtho = false;
  _impl->axisView = false;
  setGrid(0, false);

  // Nothing to save across the switch: the orthographic range overwrites the
  // near plane on the way out (it goes negative), and on the way back the
  // perspective one is derived from the orbit distance again -- which may have
  // changed in between, so re-deriving is the more correct answer anyway.
  cam->setProjectionType(type);
  syncProjection();
}

PhCameraComponent3d::ProjectionType
PhCameraControllerComponent3d::getProjectionType() const {
  auto *node = getNode();
  auto *cam = node ? node->getComponent<PhCameraComponent3d>() : nullptr;
  return cam ? cam->getProjectionType()
             : PhCameraComponent3d::ProjectionType::Perspective;
}

void PhCameraControllerComponent3d::toggleProjectionType() {
  setProjectionType(getProjectionType() ==
                            PhCameraComponent3d::ProjectionType::Perspective
                        ? PhCameraComponent3d::ProjectionType::Orthographic
                        : PhCameraComponent3d::ProjectionType::Perspective);
}

bool PhCameraControllerComponent3d::isInputActive() const {
  return _impl->inputActive;
}

void PhCameraControllerComponent3d::onStart() {
  initTarget();
  updateAspectRatio();
}

void PhCameraControllerComponent3d::onStop() { resetDrag(); }

// ---------------------------------------------------------------------------
// onEvent dispatch
// ---------------------------------------------------------------------------
bool PhCameraControllerComponent3d::onEvent(const PhEvent &event) {
  if (auto *e = std::get_if<PhMouseButtonEvent>(&event))
    return onMouseButton(*e);
  if (auto *e = std::get_if<PhMouseMoveEvent>(&event))
    return onMouseMove(*e);
  if (auto *e = std::get_if<PhMouseScrollEvent>(&event))
    return onMouseScroll(*e);
  if (auto *e = std::get_if<PhViewportResizeEvent>(&event))
    return onViewportResize(*e);
  return false;
}

// ---------------------------------------------------------------------------
// Mouse button: begin drag on press, end on release.
// Never returns true — press/release are not consumed so other components
// can also react. The priority system (PhScene3d) ensures the gizmo runs
// first; by the time this component sees a press the gizmo has already
// decided whether to consume it.
// ---------------------------------------------------------------------------
bool PhCameraControllerComponent3d::onMouseButton(const PhMouseButtonEvent &e) {
  if (!_impl->inputActive || !getNode())
    return false;

  // The middle (wheel) button drives the camera: orbit, or pan with Shift.
  // Alt+left stands in for it, as Blender's "Emulate 3 Button Mouse" does, for
  // setups without a usable middle button (e.g. Remote Desktop). Shift+left
  // pans as well, as in the 2D viewport. A plain left press is reserved for
  // selection / gizmo interaction.
  if (e.action == PhMouseButtonEvent::Action::Press) {
    const bool modifiedLeft = e.button == PhMouseButtonEvent::Button::Left &&
                              (e.modifiers & (PhModShift | PhModAlt));
    if (e.button == PhMouseButtonEvent::Button::Middle || modifiedLeft)
      beginDrag(e.button, e.modifiers, e.x, e.y);
  } else if (e.button == _impl->dragButton) {
    resetDrag();
  }

  return false; // never consume press/release
}

// ---------------------------------------------------------------------------
// Mouse move: consume while dragging so nothing else interferes.
// ---------------------------------------------------------------------------
bool PhCameraControllerComponent3d::onMouseMove(const PhMouseMoveEvent &e) {
  if (!_impl->inputActive || !getNode())
    return false;
  if (_impl->dragMode == DragMode::None)
    return false;
  applyDragDelta(e.x, e.y);
  return true;
}

bool PhCameraControllerComponent3d::onMouseScroll(const PhMouseScrollEvent &e) {
  if (!_impl->inputActive || !getNode())
    return false;

  using Source = PhMouseScrollEvent::Source;
  using Gesture = PhMouseScrollEvent::Gesture;

  // Pinch → zoom.
  if (e.gesture == Gesture::Zoom) {
    applyZoom(e.dy * kPinchZoomSensitivity);
    return true;
  }

  // Touchpad 2-finger scroll → orbit, or pan while Shift is held. Each event is
  // an incremental delta, so snapshot the live pose as the baseline first.
  // Sign conventions (flip here if a "natural scrolling" setting inverts them):
  //   dx>0 (right) → yaw CCW,  dx<0 (left) → yaw CW
  //   dy>0 (up)    → pitch CW, dy<0 (down) → pitch CCW
  if (e.source == Source::Touchpad) {
    beginGesture();
    if (e.modifiers & PhModShift)
      applyPan(-e.dx * kTouchpadPanSensitivity,
               -e.dy * kTouchpadPanSensitivity);
    else {
      const float touchpad = _impl->orbitSensitivity * kTouchpadOrbitRatio;
      orbitApply(e.dx * touchpad, e.dy * touchpad);
    }
    return true;
  }

  // Mouse wheel → zoom (unchanged).
  applyZoom(e.dy * _impl->zoomSensitivity * (_impl->invertZoom ? -1.0f : 1.0f));
  return true;
}

bool PhCameraControllerComponent3d::onViewportResize(
    const PhViewportResizeEvent &e) {
  if (e.width > 0)
    _impl->viewW = static_cast<int>(e.width);
  if (e.height > 0)
    _impl->viewH = static_cast<int>(e.height);
  updateAspectRatio();
  return false;
}

// ---------------------------------------------------------------------------
// Drag implementation
// ---------------------------------------------------------------------------
void PhCameraControllerComponent3d::beginDrag(PhMouseButtonEvent::Button button,
                                              uint32_t modifiers, float x,
                                              float y) {
  auto *node = getNode();
  if (!node)
    return;

  // Middle (or Alt+left) drag orbits; holding Shift turns it into a pan
  // (MMB / Alt+LMB = orbit, Shift+MMB / Shift+LMB / Shift+Alt+LMB = pan).
  bool isPan = (modifiers & PhModShift) != 0;

  _impl->dragMode = isPan ? DragMode::Pan : DragMode::Orbit;
  _impl->dragButton = button;
  _impl->pressX = x;
  _impl->pressY = y;
  beginGesture();
}

void PhCameraControllerComponent3d::resetDrag() {
  _impl->dragMode = DragMode::None;
  _impl->dragButton = PhMouseButtonEvent::Button::Other;
}

void PhCameraControllerComponent3d::applyDragDelta(float x, float y) {
  const float dx = x - _impl->pressX;
  const float dy = y - _impl->pressY;

  switch (_impl->dragMode) {
  case DragMode::Orbit:
    orbitBy(dx, dy);
    break;
  case DragMode::Pan:
    panBy(dx, dy);
    break;
  case DragMode::None:
    break;
  }
}

void PhCameraControllerComponent3d::orbitApply(float yawAngle,
                                               float pitchAngle) {
  auto *node = getNode();
  if (!node)
    return;

  // Orbiting breaks an axis snap: the grid returns to the ground plane, and if
  // the ortho was auto-entered from perspective it reverts to perspective too
  // (Blender's "Auto Perspective"). A manually chosen ortho stays orthographic.
  if (_impl->axisView) {
    _impl->axisView = false;
    if (_impl->autoOrtho)
      setProjectionType(PhCameraComponent3d::ProjectionType::Perspective);
    else
      setGrid(0, false);
  }

  // Trackball orbit: compose a yaw around world up with a pitch around the
  // camera's own right axis and apply it to both the offset and the
  // orientation. Working entirely in quaternions avoids the spherical-angle
  // pole singularity (and the degenerate lookAt at the poles), so the view can
  // be spun freely over the top and bottom just like Blender.
  const PhVector3f worldUp(0, 1, 0);
  const PhVector3f right = (_impl->savedRot * PhVector3f(1, 0, 0)).normalized();

  const PhQuaternionf rotation =
      (PhQuaternionf(worldUp, yawAngle) * PhQuaternionf(right, pitchAngle))
          .normalized();

  const PhVector3f offset = _impl->savedPos - _impl->savedTarget;
  node->transform().setPosition(_impl->savedTarget + rotation * offset);
  node->transform().setRotation((rotation * _impl->savedRot).normalized());
}

void PhCameraControllerComponent3d::applyOrbit(float dx, float dy) {
  orbitApply(-dx * _impl->orbitSensitivity, -dy * _impl->orbitSensitivity);
}

void PhCameraControllerComponent3d::orbitStep(float yawDegrees,
                                              float pitchDegrees) {
  auto *node = getNode();
  if (!node)
    return;
  // Snapshot the live pose as the baseline, then rotate by the exact angles.
  beginGesture();

  constexpr float kDegToRad = std::numbers::pi_v<float> / 180.0f;
  orbitApply(yawDegrees * kDegToRad, pitchDegrees * kDegToRad);
}

void PhCameraControllerComponent3d::applyPan(float dx, float dy) {
  auto *node = getNode();
  if (!node)
    return;

  // One pixel of drag is one pixel of travel for whatever sits at the pivot's
  // depth, so the thing that was grabbed stays under the cursor.
  const float scale =
      worldPerPixel((_impl->savedPos - _impl->savedTarget).norm());

  PhVector3f right = _impl->savedRot * PhVector3f(1, 0, 0);
  PhVector3f up = _impl->savedRot * PhVector3f(0, 1, 0);
  PhVector3f delta = right * (dx * scale) + up * (-dy * scale);

  // Panning shifts the camera and its pivot by the same delta, so the view
  // direction is unchanged. Keep the saved orientation instead of re-deriving
  // it with lookAt, whose fixed world-up degenerates in the top/bottom views
  // where the view direction is parallel to it.
  node->transform().setPosition(_impl->savedPos + delta);
  node->transform().setRotation(_impl->savedRot);
  _impl->target = _impl->savedTarget + delta;
}

void PhCameraControllerComponent3d::applyZoom(float delta) {
  setOrbitDistance(orbitDistance() * (1.0f - delta));
}

void PhCameraControllerComponent3d::setOrbitDistance(float distance) {
  auto *node = getNode();
  if (!node)
    return;
  initTarget();
  auto &t = node->transform();
  const PhVector3f fromTarget = t.position() - _impl->target;
  const PhVector3f dir = fromTarget.norm() > 1e-5f ? fromTarget.normalized()
                                                   : -t.forward().normalized();
  t.setPosition(_impl->target +
                dir * std::clamp(distance, kMinDistance, kMaxDistance));
  syncProjection();
}

float PhCameraControllerComponent3d::worldPerPixel(float distance) const {
  auto *node = getNode();
  auto *cam = node ? node->getComponent<PhCameraComponent3d>() : nullptr;
  const float fovRadians = (cam ? cam->getFieldOfView() : 60.0f) *
                           (std::numbers::pi_v<float> / 180.0f);
  return 2.0f * std::clamp(distance, kMinDistance, kMaxDistance) *
         std::tan(fovRadians * 0.5f) / float(std::max(_impl->viewH, 1));
}

void PhCameraControllerComponent3d::initTarget() {
  if (_impl->targetInitialized || !getNode())
    return;
  auto &t = getNode()->transform();
  _impl->target = t.position() + t.forward().normalized() * 5.0f;
  _impl->targetInitialized = true;
  syncProjection();
}

void PhCameraControllerComponent3d::updateAspectRatio() {
  if (!getNode())
    return;
  auto *cam = getNode()->getComponent<PhCameraComponent3d>();
  // A view's camera is as large as the view: its picture is the viewport.
  if (cam && _impl->viewW > 0 && _impl->viewH > 0)
    cam->setResolution({_impl->viewW, _impl->viewH});
  syncProjection();
}

void PhCameraControllerComponent3d::syncProjection() {
  // Each half returns immediately for the projection it does not describe.
  updateNearPlane();
  syncOrthographicExtents();
}

void PhCameraControllerComponent3d::updateNearPlane() {
  auto *node = getNode();
  auto *cam = node ? node->getComponent<PhCameraComponent3d>() : nullptr;
  if (!cam || cam->getProjectionType() !=
                  PhCameraComponent3d::ProjectionType::Perspective)
    return;
  // Near ~ 1% of the orbit distance keeps small subjects from being clipped up
  // close while leaving depth precision ample; clamp so it never gets extreme.
  cam->setNearPlane(std::clamp(orbitDistance() * 0.01f, 0.001f, 0.1f));
}

float PhCameraControllerComponent3d::orbitDistance() {
  auto *node = getNode();
  if (!node)
    return kMinDistance;
  initTarget();
  const float distance = (node->transform().position() - _impl->target).norm();
  return std::clamp(distance, kMinDistance, kMaxDistance);
}

void PhCameraControllerComponent3d::syncOrthographicExtents() {
  auto *node = getNode();
  auto *cam = node ? node->getComponent<PhCameraComponent3d>() : nullptr;
  if (!cam || cam->getProjectionType() !=
                  PhCameraComponent3d::ProjectionType::Orthographic)
    return;

  // Match what the perspective camera would frame at the pivot, so toggling
  // between the projections keeps the subject the same size and dollying keeps
  // driving the zoom.
  const float fovRadians =
      cam->getFieldOfView() * (std::numbers::pi_v<float> / 180.0f);
  const float halfHeight = orbitDistance() * std::tan(fovRadians * 0.5f);
  const float halfWidth = halfHeight * cam->getAspectRatio();
  // An orthographic box has no apex, so it can extend behind the camera: use a
  // symmetric depth range to keep geometry between the camera and the pivot
  // from being near-clipped as the view dollies in.
  const float far = cam->getFarPlane();
  cam->setOrthographic(-halfWidth, halfWidth, -halfHeight, halfHeight, -far,
                       far);
}
