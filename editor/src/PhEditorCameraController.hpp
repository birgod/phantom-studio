#pragma once

#include <PhEventServer.hpp>
#include <PhQuaternion.hpp>
#include <PhVector.hpp>
#include <QObject>
#include <cstdint>

class PhNode3d;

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
  void resize(int w, int h);
  void setEnabled(bool enabled);

  bool isDragging() const { return _dragMode != DragMode::None; }

private:
  void onMouseButton(const PhMouseButtonEvent &e);
  void onMouseMove(const PhMouseMoveEvent &e);
  void onMouseScroll(const PhMouseScrollEvent &e);

  enum class DragMode { None, Orbit, Pan };

  void beginDrag(PhMouseButtonEvent::Button button, uint32_t modifiers, float x,
                 float y);
  void resetDrag();
  void applyDragDelta(float x, float y);
  void initializeTargetPosition();
  void lookAtTarget();
  float distanceToTarget(const PhVector3f &cameraPosition) const;
  void applyOrbit(float dx, float dy);
  void applyPan(float dx, float dy);
  void applyZoom(float delta);
  void updateCameraAspectRatio();
  void clearCameraPropertyChangeConnection();
  void attachCameraPropertyChangeConnection();
  void syncTargetToCameraTransform();

  PhNode3d *_cameraNode = nullptr;
  uint64_t _cameraPropertyChangeConnectionId = 0;
  int _viewW = 1;
  int _viewH = 1;

  PhVector3f _targetPosition;
  bool _targetInitialized = false;

  float _pressX = 0.0f;
  float _pressY = 0.0f;
  PhVector3f _savedPos;
  PhQuaternionf _savedRot;
  PhVector3f _savedTargetPosition;

  DragMode _dragMode = DragMode::None;
  PhMouseButtonEvent::Button _dragButton = PhMouseButtonEvent::Button::Other;
  bool _applyingCameraChange = false;
  bool _enabled = false;

  PhEventServer::ListenerId _mouseButtonListenerId = 0;
  PhEventServer::ListenerId _mouseMoveListenerId = 0;
  PhEventServer::ListenerId _mouseScrollListenerId = 0;

  static constexpr float kOrbitSensitivity = 0.005f;
  static constexpr float kScrollZoomSensitivity = 0.001f;
  static constexpr float kMinDistance = 0.1f;
  static constexpr float kMaxDistance = 1000.0f;
};
