#pragma once

#include "PhSceneView.hpp"
#include "PhSelectionModel.hpp"
#include <PhCanvasControllerComponent2d.hpp>
#include <PhTransformGizmoComponent2d.hpp>
#include <PhVectorShapeEditComponent2d.hpp>
#include <PhWarpEditComponent2d.hpp>
#include <QPointF>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>
#include <string>

class PhScene2d;

class PhScene2dView : public PhSceneView {
  Q_OBJECT
  QML_NAMED_ELEMENT(PhScene2dView)
  Q_PROPERTY(float viewZoom READ viewZoom NOTIFY viewChanged)
  Q_PROPERTY(QPointF viewOffset READ viewOffset NOTIFY viewChanged)
  // 0 = Transform (gizmo), 1 = Warp, 2 = Mask (polygon outline editing).
  Q_PROPERTY(
      int toolMode READ toolMode WRITE setToolMode NOTIFY toolModeChanged)

public:
  explicit PhScene2dView(QQuickItem *parent = nullptr);
  ~PhScene2dView() override;

  void setSceneId(std::string sceneId);
  void clearScene() override;

  void setSelectionModel(PhSelectionModel *selection);

  float viewZoom() const;
  QPointF viewOffset() const;

  int toolMode() const { return _toolMode; }
  void setToolMode(int mode);

  Q_INVOKABLE void resetView();
  // Drop a unified drag descriptor at a viewport point; the engine instancer
  // builds the node and it is placed at the mapped canvas position.
  Q_INVOKABLE void dropItem(const QString &descriptor, qreal viewportX,
                            qreal viewportY);

  // Arrow-key nudge of the warp tool's selected control points. dirX/dirY are
  // -1/0/1 in screen orientation (up = +screen); fine uses a smaller step.
  Q_INVOKABLE void nudgeWarp(int dirX, int dirY, bool fine);
  // Mask tool: arrow-key nudge of the selected outline points, and Delete.
  Q_INVOKABLE void nudgeMask(int dirX, int dirY, bool fine);
  Q_INVOKABLE void deleteMaskSelection();

signals:
  void viewChanged();
  void toolModeChanged();

protected:
  void onViewportResized(uint32_t w, uint32_t h) override;
  void onHoverEntered() override;
  void onHoverLeft() override;
  void onHoverMoved(float x, float y) override;
  void onAfterMousePress(const PhMouseButtonEvent &event,
                         bool consumed) override;
  void onAfterMouseMove() override;
  void onAfterMouseRelease(const PhMouseButtonEvent &event) override;
  void onAfterWheelScroll() override;
  void onRuntimeChanged() override;
  void refreshRenderRequest() override { updateRuntimeRenderRequest(); }
  void onPreRender() override;
  void doRender() override;
  QSGNode *doUpdatePaintNode(QSGNode *oldNode) override;
  void doInvalidateSceneGraph() override;

private:
  QPointF viewportToWorld(const QPointF &vp) const;
  void setSelectedNodeId(std::string objectId);
  void reflectSelection(const PhSelectionModel::Selection &selection);
  void refreshViewState(bool notify = true);
  void updateRuntimeRenderRequest();

  // Overlay attachment: gizmo in Transform mode, warp editor in Warp mode.
  void detachOverlays(const std::string &nodeId);
  void attachOverlay(const std::string &nodeId);

  class PhScene2dViewNode;
  PhScene2dViewNode *_sceneNode = nullptr;

  bool _hasScene2d = false;
  std::string _selectedObjectId;
  PhSelectionModel *_selection = nullptr;
  bool _pendingViewFit = false;
  float _viewZoom = 1.0f;
  QPointF _viewOffset{0.0, 0.0};

  int _toolMode = 0;

  std::shared_ptr<PhTransformGizmoComponent2d> _gizmoComponent;
  std::shared_ptr<PhWarpEditComponent2d> _warpEditComponent;
  std::shared_ptr<PhVectorShapeEditComponent2d> _maskEditComponent;
  std::shared_ptr<PhCanvasControllerComponent2d> _canvasController;
};
