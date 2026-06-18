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

  void setScene(PhScene3d *scene);
  using PhSceneView::setScene;

  void setCameraNode(PhNode3d *node);
  void setTargetPosition(const PhVector3f &pos);
  void setSelectedNode(PhNode3d *node);
  void setSelectionModel(PhSelectionModel *selection);

  int gizmoMode() const;
  void setGizmoMode(int mode);

signals:
  void gizmoModeChanged();

protected:
  void setScene(PhScene *scene) override;
  void onViewportResized(uint32_t w, uint32_t h) override;
  void onHoverEntered() override;
  void onHoverLeft() override;
  void onHoverMoved(float x, float y) override;
  void onAfterMousePress(const PhMouseButtonEvent &event,
                         bool consumed) override;
  void onAfterMouseRelease(const PhMouseButtonEvent &event) override;
  void onRuntimeChanged() override;
  void doRender() override;
  QSGNode *doUpdatePaintNode(QSGNode *oldNode) override;
  void doInvalidateSceneGraph() override;

private:
  void reflectSelection(const PhSelectionModel::Selection &selection);
  void updateRuntimeRenderRequest();

  class PhScene3dViewNode;
  PhScene3dViewNode *_node = nullptr;
  PhScene3d *_scene3d = nullptr;

  PhNode3d *_cameraNode = nullptr;
  std::string _cameraNodeId;
  std::string _cameraComponentId;
  std::shared_ptr<PhCameraControllerComponent3d> _cameraComponent;

  PhNode3d *_selectedNode = nullptr;
  std::string _selectedObjectId;
  PhSelectionModel *_selection = nullptr;
  std::shared_ptr<PhGizmoComponent3d> _gizmoComponent;
  int _gizmoMode = 0;

  // Click-to-select: plain left-drag orbits the camera, so we only pick when
  // the press wasn't consumed by the gizmo and the release is a click (no drag
  // beyond a small threshold). Press position is in logical viewport pixels.
  QPointF _pressPos;
  bool _pressForSelect = false;
};
