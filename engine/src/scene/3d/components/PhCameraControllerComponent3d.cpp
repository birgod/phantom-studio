#include "PhCameraControllerComponent3d.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhEvent.hpp"
#include "PhNode3d.hpp"
#include <algorithm>
#include <cmath>

static constexpr float kOrbitSensitivity = 0.005f;
static constexpr float kScrollZoomSensitivity = 0.001f;
static constexpr float kMinDistance = 0.1f;
static constexpr float kMaxDistance = 1000.0f;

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
};

PhCameraControllerComponent3d::PhCameraControllerComponent3d()
    : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhCameraControllerComponent3d::~PhCameraControllerComponent3d() = default;

void PhCameraControllerComponent3d::setTarget(const PhVector3f &pos) {
  _impl->target = pos;
  _impl->targetInitialized = true;
}

PhVector3f PhCameraControllerComponent3d::getTarget() {
  initTarget();
  return _impl->target;
}

void PhCameraControllerComponent3d::setInputActive(bool active) {
  _impl->inputActive = active;
  if (!active) resetDrag();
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
  if (!_impl->inputActive || !getNode()) return false;

  bool isControlButton = (e.button == PhMouseButtonEvent::Button::Left ||
                          e.button == PhMouseButtonEvent::Button::Middle);
  if (!isControlButton) return false;

  if (e.action == PhMouseButtonEvent::Action::Press)
    beginDrag(e.button, e.modifiers, e.x, e.y);
  else if (e.button == _impl->dragButton)
    resetDrag();

  return false; // never consume press/release
}

// ---------------------------------------------------------------------------
// Mouse move: consume while dragging so nothing else interferes.
// ---------------------------------------------------------------------------
bool PhCameraControllerComponent3d::onMouseMove(const PhMouseMoveEvent &e) {
  if (!_impl->inputActive || !getNode()) return false;
  if (_impl->dragMode == DragMode::None) return false;
  applyDragDelta(e.x, e.y);
  return true;
}

bool PhCameraControllerComponent3d::onMouseScroll(const PhMouseScrollEvent &e) {
  if (!_impl->inputActive || !getNode()) return false;
  applyZoom(e.dy * kScrollZoomSensitivity);
  return true;
}

bool PhCameraControllerComponent3d::onViewportResize(
    const PhViewportResizeEvent &e) {
  if (e.width > 0) _impl->viewW = static_cast<int>(e.width);
  if (e.height > 0) _impl->viewH = static_cast<int>(e.height);
  updateAspectRatio();
  return false;
}

// ---------------------------------------------------------------------------
// Drag implementation
// ---------------------------------------------------------------------------
void PhCameraControllerComponent3d::beginDrag(
    PhMouseButtonEvent::Button button, uint32_t modifiers, float x, float y) {
  auto *node = getNode();
  if (!node) return;

  bool isPan = (button == PhMouseButtonEvent::Button::Middle) ||
               (button == PhMouseButtonEvent::Button::Left &&
                (modifiers & PhModShift));

  _impl->dragMode = isPan ? DragMode::Pan : DragMode::Orbit;
  _impl->dragButton = button;
  _impl->pressX = x;
  _impl->pressY = y;

  auto &t = node->transform();
  _impl->savedPos = t.position();
  _impl->savedRot = t.rotation();
  initTarget();
  _impl->savedTarget = _impl->target;
}

void PhCameraControllerComponent3d::resetDrag() {
  _impl->dragMode = DragMode::None;
  _impl->dragButton = PhMouseButtonEvent::Button::Other;
}

void PhCameraControllerComponent3d::applyDragDelta(float x, float y) {
  float dx = -(x - _impl->pressX);
  float dy = -(y - _impl->pressY);

  auto *node = getNode();
  if (!node) return;

  auto &t = node->transform();
  t.setPosition(_impl->savedPos);
  t.setRotation(_impl->savedRot);
  _impl->target = _impl->savedTarget;

  switch (_impl->dragMode) {
  case DragMode::Orbit: applyOrbit(dx, dy); break;
  case DragMode::Pan:   applyPan(dx, dy);   break;
  case DragMode::None:  break;
  }
}

void PhCameraControllerComponent3d::applyOrbit(float dx, float dy) {
  auto *node = getNode();
  if (!node) return;

  PhVector3f offset = _impl->savedPos - _impl->savedTarget;
  float radius = std::clamp(offset.norm(), kMinDistance, kMaxDistance);
  float yaw = std::atan2(offset.x(), offset.z());
  float pitch = std::asin(std::clamp(offset.y() / radius, -1.0f, 1.0f));

  yaw -= dx * kOrbitSensitivity;
  pitch = std::clamp(pitch - dy * kOrbitSensitivity, -1.4f, 1.4f);

  PhVector3f newOffset(radius * std::cos(pitch) * std::sin(yaw),
                       radius * std::sin(pitch),
                       radius * std::cos(pitch) * std::cos(yaw));

  node->transform().setPosition(_impl->savedTarget + newOffset);
  lookAtTarget();
}

void PhCameraControllerComponent3d::applyPan(float dx, float dy) {
  auto *node = getNode();
  if (!node) return;

  PhVector3f offset = _impl->savedPos - _impl->savedTarget;
  float dist = std::clamp(offset.norm(), kMinDistance, kMaxDistance);
  float scaleX = dist / std::max(_impl->viewW, 1);
  float scaleY = dist / std::max(_impl->viewH, 1);

  PhVector3f right = _impl->savedRot * PhVector3f(1, 0, 0);
  PhVector3f up    = _impl->savedRot * PhVector3f(0, 1, 0);
  PhVector3f delta = right * (dx * scaleX) + up * (-dy * scaleY);

  node->transform().setPosition(_impl->savedPos + delta);
  _impl->target = _impl->savedTarget + delta;
  lookAtTarget();
}

void PhCameraControllerComponent3d::applyZoom(float delta) {
  auto *node = getNode();
  if (!node) return;
  initTarget();
  auto &t = node->transform();
  PhVector3f fromTarget = t.position() - _impl->target;
  float dist = std::clamp(fromTarget.norm(), kMinDistance, kMaxDistance);
  float newDist = std::clamp(dist * (1.0f - delta), kMinDistance, kMaxDistance);
  PhVector3f dir = dist > 1e-5f ? fromTarget.normalized()
                                 : -t.forward().normalized();
  t.setPosition(_impl->target + dir * newDist);
}

void PhCameraControllerComponent3d::initTarget() {
  if (_impl->targetInitialized || !getNode()) return;
  auto &t = getNode()->transform();
  _impl->target = t.position() + t.forward().normalized() * 5.0f;
  _impl->targetInitialized = true;
}

void PhCameraControllerComponent3d::lookAtTarget() {
  if (getNode()) getNode()->transform().lookAt(_impl->target);
}

void PhCameraControllerComponent3d::updateAspectRatio() {
  if (!getNode()) return;
  auto *cam = getNode()->getComponent<PhCameraComponent3d>();
  if (cam && _impl->viewH > 0)
    cam->setAspectRatio(float(_impl->viewW) / float(_impl->viewH));
}
