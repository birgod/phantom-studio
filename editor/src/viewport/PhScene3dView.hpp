#pragma once

#include "PhSceneView.hpp"
#include "PhSelectionModel.hpp"
#include <PhCameraControllerComponent3d.hpp>
#include <PhGizmoComponent3d.hpp>
#include <PhVector.hpp>
#include <QPointF>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>
#include <string>

class PhScene3d;
class PhNode3d;
class PhCameraComponent3d;

class PhScene3dView : public PhSceneView {
  Q_OBJECT
  QML_NAMED_ELEMENT(PhScene3dView)
  Q_PROPERTY(
      int gizmoMode READ gizmoMode WRITE setGizmoMode NOTIFY gizmoModeChanged)

public:
  explicit PhScene3dView(QQuickItem *parent = nullptr);
  ~PhScene3dView() override;

  void setSceneId(std::string sceneId);
  void clearScene() override;

  void setCameraNodeId(std::string objectId);
  void setTargetPosition(const PhVector3f &pos);
  void setSelectionModel(PhSelectionModel *selection);

  int gizmoMode() const;
  void setGizmoMode(int mode);

  // Editor camera persistence. The cached state is refreshed (asynchronously,
  // via the scene thread) after every camera-moving interaction; restore pushes
  // a saved position/pivot back onto the editor camera node.
  bool hasCameraState() const { return _cameraStateValid; }
  PhVector3f cameraPosition() const { return _cameraStatePos; }
  PhVector3f cameraTarget() const { return _cameraStateTarget; }
  void applyCameraState(const PhVector3f &position, const PhVector3f &target);

signals:
  void gizmoModeChanged();
  void cameraStateChanged();

protected:
  void onViewportResized(uint32_t w, uint32_t h) override;
  void onHoverEntered() override;
  void onHoverLeft() override;
  void onHoverMoved(float x, float y) override;
  void onAfterMousePress(const PhMouseButtonEvent &event,
                         bool consumed) override;
  void onAfterMouseRelease(const PhMouseButtonEvent &event) override;
  void onAfterWheelScroll() override;
  void onRuntimeChanged() override;
  void refreshRenderRequest() override { updateRuntimeRenderRequest(); }
  void doRender() override;
  QSGNode *doUpdatePaintNode(QSGNode *oldNode) override;
  void doInvalidateSceneGraph() override;

private:
  void setSelectedNodeId(std::string objectId);
  void reflectSelection(const PhSelectionModel::Selection &selection);
  void updateRuntimeRenderRequest();
  // Reads the editor camera's current position/pivot off the scene thread and
  // caches it on the GUI thread, emitting cameraStateChanged() so the session
  // can be persisted.
  void captureCameraState();

  class PhScene3dViewNode;
  PhScene3dViewNode *_node = nullptr;
  bool _hasScene3d = false;

  std::string _cameraNodeId;
  std::string _cameraComponentId;
  std::shared_ptr<PhCameraControllerComponent3d> _cameraComponent;

  std::string _selectedObjectId;
  PhSelectionModel *_selection = nullptr;
  std::shared_ptr<PhGizmoComponent3d> _gizmoComponent;
  int _gizmoMode = 0;

  // Cached editor camera state (GUI thread), kept in sync with the scene-thread
  // camera node so the view can be saved/restored per scene.
  PhVector3f _cameraStatePos;
  PhVector3f _cameraStateTarget;
  bool _cameraStateValid = false;

  // Click-to-select: plain left-drag orbits the camera, so we only pick when
  // the press wasn't consumed by the gizmo and the release is a click (no drag
  // beyond a small threshold). Press position is in logical viewport pixels.
  QPointF _pressPos;
  bool _pressForSelect = false;
};
