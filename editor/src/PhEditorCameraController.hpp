#pragma once

#include <PhQuaternion.hpp>
#include <PhVector.hpp>
#include <QObject>
#include <QPointF>
#include <cstdint>

class PhNode3d;
class QMouseEvent;
class QWheelEvent;

// Blender-style 3D viewport camera controller.
// Attach to a PhNode3d that owns a PhCameraComponent3d component.
//
// Controls:
//   LMB drag              → turntable orbit around pivot
//   MMB drag              → pan (camera + pivot translate together)
//   Shift + LMB drag      → pan (camera + pivot translate together)
//   Scroll wheel          → dolly zoom
class PhEditorCameraController : public QObject {
  Q_OBJECT

public:
  explicit PhEditorCameraController(QObject *parent = nullptr);
  ~PhEditorCameraController() override;

  void setCameraNode(PhNode3d *node);
  void setTargetPosition(const PhVector3f &pos);

  // Returns true if this button+modifier combo starts a drag
  bool isControlButton(Qt::MouseButton button,
                       Qt::KeyboardModifiers mods) const;
  bool isDragging() const { return _dragMode != DragMode::None; }

  void mousePressEvent(QMouseEvent *e);
  void mouseMoveEvent(QMouseEvent *e);
  void mouseReleaseEvent(QMouseEvent *e);
  void wheelEvent(QWheelEvent *e);
  void resize(int w, int h);

private:
  enum class DragMode { None, Orbit, Pan };

  void beginDrag(Qt::MouseButton button, Qt::KeyboardModifiers mods,
                 const QPointF &position);
  void resetDrag();
  void applyDragDelta(const QPointF &position);
  void initializeTargetPosition();
  void lookAtTarget();
  float distanceToTarget(const PhVector3f &cameraPosition) const;
  void applyOrbit(float dx, float dy);
  void applyPan(float dx, float dy);
  void applyZoom(float delta);
  void updateCameraAspectRatio();
  void clearCameraListener();
  void attachCameraListener();
  void syncTargetToCameraTransform();

  PhNode3d *_cameraNode = nullptr;
  uint64_t _cameraListenerId = 0;
  int _viewW = 1;
  int _viewH = 1;

  PhVector3f _targetPosition;
  bool _targetInitialized = false;

  // State saved at mouse press
  QPointF _pressPoint;
  PhVector3f _savedPos;
  PhQuaternionf _savedRot;
  PhVector3f _savedTargetPosition;

  DragMode _dragMode = DragMode::None;
  Qt::MouseButton _dragButton = Qt::NoButton;
  bool _applyingCameraChange = false;

  static constexpr float kOrbitSensitivity = 0.005f;
  static constexpr float kScrollZoomSensitivity = 0.001f;
  static constexpr float kMinDistance = 0.1f;
  static constexpr float kMaxDistance = 1000.0f;
};
