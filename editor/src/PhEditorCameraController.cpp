#include "PhEditorCameraController.hpp"
#include <PhCameraComponent3d.hpp>
#include <PhEngine.hpp>
#include <PhEventServer.hpp>
#include <PhNode3d.hpp>
#include <PhObject.hpp>
#include <PhTransform.hpp>
#include <QMetaObject>
#include <QPointer>
#include <algorithm>
#include <cmath>

namespace {

int positiveDimension(int value) { return value > 0 ? value : 1; }

class ScopedCameraChange {
public:
  explicit ScopedCameraChange(bool &flag) : _flag(flag) { _flag = true; }
  ~ScopedCameraChange() { _flag = false; }

private:
  bool &_flag;
};

} // namespace

PhEditorCameraController::PhEditorCameraController(QObject *parent)
    : QObject(parent) {
  auto *es = PhEngine::getInstance().getSubsystem<PhEventServer>();
  if (!es)
    return;

  QPointer<PhEditorCameraController> guard(this);

  _mouseButtonListenerId =
      es->subscribe<PhMouseButtonEvent>([guard](const PhMouseButtonEvent &e) {
        if (guard)
          guard->onMouseButton(e);
      });

  _mouseMoveListenerId =
      es->subscribe<PhMouseMoveEvent>([guard](const PhMouseMoveEvent &e) {
        if (guard)
          guard->onMouseMove(e);
      });

  _mouseScrollListenerId =
      es->subscribe<PhMouseScrollEvent>([guard](const PhMouseScrollEvent &e) {
        if (guard)
          guard->onMouseScroll(e);
      });
}

PhEditorCameraController::~PhEditorCameraController() {
  clearCameraPropertyChangeConnection();

  auto *es = PhEngine::getInstance().getSubsystem<PhEventServer>();
  if (!es)
    return;

  es->unsubscribe(_mouseButtonListenerId);
  es->unsubscribe(_mouseMoveListenerId);
  es->unsubscribe(_mouseScrollListenerId);
}

void PhEditorCameraController::setCameraNode(PhNode3d *node) {
  resetDrag();
  clearCameraPropertyChangeConnection();
  _cameraNode = node;
  _targetInitialized = false;
  initializeTargetPosition();
  updateCameraAspectRatio();
  attachCameraPropertyChangeConnection();
}

void PhEditorCameraController::setTargetPosition(const PhVector3f &pos) {
  _targetPosition = pos;
  _targetInitialized = true;
}

void PhEditorCameraController::resize(int w, int h) {
  _viewW = positiveDimension(w);
  _viewH = positiveDimension(h);
  updateCameraAspectRatio();
}

void PhEditorCameraController::setEnabled(bool enabled) {
  _enabled = enabled;
  if (!_enabled)
    resetDrag();
}

void PhEditorCameraController::onMouseButton(const PhMouseButtonEvent &e) {
  if (!_enabled || !_cameraNode)
    return;

  if (e.action == PhMouseButtonEvent::Action::Press) {
    bool isControl = (e.button == PhMouseButtonEvent::Button::Left ||
                      e.button == PhMouseButtonEvent::Button::Middle);
    if (!isControl)
      return;
    beginDrag(e.button, e.modifiers, e.x, e.y);
  } else {
    if (e.button == _dragButton)
      resetDrag();
  }
}

void PhEditorCameraController::onMouseMove(const PhMouseMoveEvent &e) {
  if (!_enabled || _dragMode == DragMode::None || !_cameraNode)
    return;
  applyDragDelta(e.x, e.y);
}

void PhEditorCameraController::onMouseScroll(const PhMouseScrollEvent &e) {
  if (!_enabled || !_cameraNode)
    return;
  float delta = e.dy * kScrollZoomSensitivity;
  if (delta != 0.0f)
    applyZoom(delta);
}

void PhEditorCameraController::beginDrag(PhMouseButtonEvent::Button button,
                                         uint32_t modifiers, float x, float y) {
  _dragButton = button;
  _pressX = x;
  _pressY = y;

  auto &t = _cameraNode->transform();
  _savedPos = t.position();
  _savedRot = t.rotation();
  initializeTargetPosition();
  _savedTargetPosition = _targetPosition;

  bool isPan =
      (button == PhMouseButtonEvent::Button::Middle) ||
      (button == PhMouseButtonEvent::Button::Left && (modifiers & PhModShift));
  _dragMode = isPan ? DragMode::Pan : DragMode::Orbit;
}

void PhEditorCameraController::resetDrag() {
  _dragMode = DragMode::None;
  _dragButton = PhMouseButtonEvent::Button::Other;
}

void PhEditorCameraController::applyDragDelta(float x, float y) {
  float dx = -(x - _pressX);
  float dy = -(y - _pressY);

  auto &t = _cameraNode->transform();
  ScopedCameraChange applying(_applyingCameraChange);
  t.setPosition(_savedPos);
  t.setRotation(_savedRot);
  _targetPosition = _savedTargetPosition;

  switch (_dragMode) {
  case DragMode::Orbit:
    applyOrbit(dx, dy);
    break;
  case DragMode::Pan:
    applyPan(dx, dy);
    break;
  case DragMode::None:
    break;
  }
}

void PhEditorCameraController::initializeTargetPosition() {
  if (!_cameraNode || _targetInitialized)
    return;

  _targetPosition = PhVector3f::Zero();
  _targetInitialized = true;
}

void PhEditorCameraController::lookAtTarget() {
  if (_cameraNode)
    _cameraNode->transform().lookAt(_targetPosition);
}

float PhEditorCameraController::distanceToTarget(
    const PhVector3f &cameraPosition) const {
  return std::clamp((cameraPosition - _targetPosition).length(), kMinDistance,
                    kMaxDistance);
}

void PhEditorCameraController::applyOrbit(float dx, float dy) {
  PhVector3f offset = _savedPos - _savedTargetPosition;
  float radius = std::clamp(offset.length(), kMinDistance, kMaxDistance);

  float yaw = std::atan2(offset.x(), offset.z());
  float pitch = std::asin(std::clamp(offset.y() / radius, -1.0f, 1.0f));

  yaw -= dx * kOrbitSensitivity;
  pitch -= dy * kOrbitSensitivity;
  pitch = std::clamp(pitch, -1.4f, 1.4f);

  PhVector3f newOffset(radius * std::cos(pitch) * std::sin(yaw),
                       radius * std::sin(pitch),
                       radius * std::cos(pitch) * std::cos(yaw));

  auto &t = _cameraNode->transform();
  ScopedCameraChange applying(_applyingCameraChange);
  t.setPosition(_savedTargetPosition + newOffset);
  lookAtTarget();
}

void PhEditorCameraController::applyPan(float dx, float dy) {
  auto &t = _cameraNode->transform();
  ScopedCameraChange applying(_applyingCameraChange);

  float dist = distanceToTarget(_savedPos);
  float scaleX = dist / float(_viewW);
  float scaleY = dist / float(_viewH);

  PhVector3f right = _savedRot * PhVector3f(1.0f, 0.0f, 0.0f);
  PhVector3f up = _savedRot * PhVector3f(0.0f, 1.0f, 0.0f);

  PhVector3f delta = right * (dx * scaleX) + up * (-dy * scaleY);

  t.setPosition(_savedPos + delta);
  _targetPosition = _savedTargetPosition + delta;
  lookAtTarget();
}

void PhEditorCameraController::applyZoom(float delta) {
  auto &t = _cameraNode->transform();
  ScopedCameraChange applying(_applyingCameraChange);

  const PhVector3f target = _targetPosition;
  const PhVector3f fromTarget = t.position() - target;
  float dist = fromTarget.length();

  float newDist = std::clamp(dist * (1.0f - delta), kMinDistance, kMaxDistance);
  PhVector3f direction =
      dist > 1e-5f ? fromTarget.normalized() : -t.forward().normalized();
  t.setPosition(target + direction * newDist);
}

void PhEditorCameraController::updateCameraAspectRatio() {
  if (!_cameraNode)
    return;

  auto *camera = _cameraNode->getComponent<PhCameraComponent3d>();
  if (!camera)
    return;

  camera->setAspectRatio(float(_viewW) / float(_viewH));
}

void PhEditorCameraController::clearCameraPropertyChangeConnection() {
  if (_cameraNode && _cameraPropertyChangeConnectionId != 0) {
    _cameraNode->disconnectPropertyChanged(_cameraPropertyChangeConnectionId);
  }
  _cameraPropertyChangeConnectionId = 0;
}

void PhEditorCameraController::attachCameraPropertyChangeConnection() {
  if (!_cameraNode)
    return;

  QPointer<PhEditorCameraController> guard(this);
  _cameraPropertyChangeConnectionId = _cameraNode->onPropertyChanged(
      [guard](const PhPropertyChangeEvent &event) {
        if (!guard || event.propertyPath != "transform")
          return;

        auto *changedObject = event.object;
        QMetaObject::invokeMethod(
            guard,
            [guard, changedObject]() {
              if (!guard || guard->_cameraNode != changedObject ||
                  guard->_applyingCameraChange ||
                  guard->_dragMode != DragMode::None)
                return;
              guard->syncTargetToCameraTransform();
            },
            Qt::QueuedConnection);
      });
}

void PhEditorCameraController::syncTargetToCameraTransform() {
  if (!_cameraNode)
    return;

  auto &t = _cameraNode->transform();
  const float distance = _targetInitialized ? distanceToTarget(t.position())
                                            : std::max(kMinDistance, 5.0f);
  _targetPosition = t.position() + t.forward().normalized() * distance;
  _targetInitialized = true;
}
