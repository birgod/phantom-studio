#include "PhEditorCameraController.hpp"
#include <PhCamera3d.hpp>
#include <PhNode3d.hpp>
#include <PhObject.hpp>
#include <PhTransform.hpp>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPointer>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace {

int positiveDimension(int value) {
  return value > 0 ? value : 1;
}

class ScopedCameraChange {
public:
  explicit ScopedCameraChange(bool &flag) : _flag(flag) { _flag = true; }
  ~ScopedCameraChange() { _flag = false; }

private:
  bool &_flag;
};

} // namespace

PhEditorCameraController::PhEditorCameraController(QObject *parent)
    : QObject(parent) {}

PhEditorCameraController::~PhEditorCameraController() { clearCameraListener(); }

void PhEditorCameraController::setCameraNode(PhNode3d *node) {
  resetDrag();
  clearCameraListener();
  _cameraNode = node;
  _targetInitialized = false;
  initializeTargetPosition();
  updateCameraAspectRatio();
  attachCameraListener();
}

void PhEditorCameraController::setTargetPosition(const PhVector3f &pos) {
  _targetPosition = pos;
  _targetInitialized = true;
}

bool PhEditorCameraController::isControlButton(Qt::MouseButton button,
                                               Qt::KeyboardModifiers mods) const {
  (void)mods;
  if (button == Qt::LeftButton || button == Qt::MiddleButton)
    return true;
  return false;
}

void PhEditorCameraController::mousePressEvent(QMouseEvent *e) {
  if (!_cameraNode)
    return;

  bool isControlDrag = isControlButton(e->button(), e->modifiers());
  if (!isControlDrag)
    return;

  beginDrag(e->button(), e->modifiers(), e->position());
  e->accept();
}

void PhEditorCameraController::mouseMoveEvent(QMouseEvent *e) {
  if (_dragMode == DragMode::None || !_cameraNode)
    return;

  applyDragDelta(e->position());
  e->accept();
}

void PhEditorCameraController::mouseReleaseEvent(QMouseEvent *e) {
  if (e->button() == _dragButton) {
    resetDrag();
    e->accept();
  }
}

void PhEditorCameraController::wheelEvent(QWheelEvent *e) {
  if (!_cameraNode)
    return;

  float delta = 0.0f;
  if (!e->angleDelta().isNull())
    delta = float(e->angleDelta().y()) * kScrollZoomSensitivity;
  else if (!e->pixelDelta().isNull())
    delta = float(e->pixelDelta().y()) * kScrollZoomSensitivity * 0.1f;

  if (delta != 0.0f)
    applyZoom(delta);

  e->accept();
}

void PhEditorCameraController::resize(int w, int h) {
  _viewW = positiveDimension(w);
  _viewH = positiveDimension(h);
  updateCameraAspectRatio();
}

void PhEditorCameraController::beginDrag(Qt::MouseButton button,
                                         Qt::KeyboardModifiers mods,
                                         const QPointF &position) {
  _dragButton = button;
  _pressPoint = position;

  auto &t = _cameraNode->transform();
  _savedPos = t.position();
  _savedRot = t.rotation();
  initializeTargetPosition();
  _savedTargetPosition = _targetPosition;

  _dragMode = (button == Qt::MiddleButton ||
               (button == Qt::LeftButton && mods.testFlag(Qt::ShiftModifier)))
                  ? DragMode::Pan
                  : DragMode::Orbit;
}

void PhEditorCameraController::resetDrag() {
  _dragMode = DragMode::None;
  _dragButton = Qt::NoButton;
}

void PhEditorCameraController::applyDragDelta(const QPointF &position) {
  float dx = -float(position.x() - _pressPoint.x());
  float dy = -float(position.y() - _pressPoint.y());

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

  // Convert offset to spherical angles (Y-up turntable)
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

  float newDist =
      std::clamp(dist * (1.0f - delta), kMinDistance, kMaxDistance);
  PhVector3f direction =
      dist > 1e-5f ? fromTarget.normalized() : -t.forward().normalized();
  t.setPosition(target + direction * newDist);
}

void PhEditorCameraController::updateCameraAspectRatio() {
  if (!_cameraNode) {
    return;
  }

  auto *camera = _cameraNode->getComponent<PhCamera3d>();
  if (!camera) {
    return;
  }

  camera->setAspectRatio(float(_viewW) / float(_viewH));
}

void PhEditorCameraController::clearCameraListener() {
  if (_cameraNode && _cameraListenerId != 0) {
    _cameraNode->removeChangeListener(_cameraListenerId);
  }
  _cameraListenerId = 0;
}

void PhEditorCameraController::attachCameraListener() {
  if (!_cameraNode) {
    return;
  }

  QPointer<PhEditorCameraController> guard(this);
  _cameraListenerId =
      _cameraNode->addChangeListener([guard](const PhObject::ChangeEvent &event) {
        if (!guard || event.property != "transform") {
          return;
        }

        auto *changedObject = event.object;
        QMetaObject::invokeMethod(
            guard,
            [guard, changedObject]() {
              if (!guard || guard->_cameraNode != changedObject ||
                  guard->_applyingCameraChange ||
                  guard->_dragMode != DragMode::None) {
                return;
              }
              guard->syncTargetToCameraTransform();
            },
            Qt::QueuedConnection);
      });
}

void PhEditorCameraController::syncTargetToCameraTransform() {
  if (!_cameraNode) {
    return;
  }

  auto &t = _cameraNode->transform();
  const float distance = _targetInitialized
                             ? distanceToTarget(t.position())
                             : std::max(kMinDistance, 5.0f);
  _targetPosition = t.position() + t.forward().normalized() * distance;
  _targetInitialized = true;
}
