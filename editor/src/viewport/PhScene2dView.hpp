#pragma once

#include "PhSceneView.hpp"
#include "PhSelectionModel.hpp"
#include <PhCanvasControllerComponent2d.hpp>
#include <PhGizmoComponent2d.hpp>
#include <PhNode2d.hpp>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>

class PhScene2d;

class PhScene2dView : public PhSceneView {
  Q_OBJECT
  QML_NAMED_ELEMENT(PhScene2dView)
  Q_PROPERTY(float viewZoom READ viewZoom NOTIFY viewChanged)
  Q_PROPERTY(QPointF viewOffset READ viewOffset NOTIFY viewChanged)

public:
  explicit PhScene2dView(QQuickItem *parent = nullptr);
  ~PhScene2dView() override;

  void setScene(PhScene2d *scene);
  using PhSceneView::setScene;

  void setSelectedNode(PhNode2d *node);
  PhNode2d *selectedNode() const;
  void setSelectionModel(PhSelectionModel *selection);

  float viewZoom() const;
  QPointF viewOffset() const;

  Q_INVOKABLE void resetView();
  // Drop a unified drag descriptor at a viewport point; the engine instancer
  // builds the node and it is placed at the mapped canvas position.
  Q_INVOKABLE void dropItem(const QString &descriptor, qreal viewportX,
                            qreal viewportY);

signals:
  void viewChanged();

protected:
  void setScene(PhScene *scene) override;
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
  void onPreRender() override;
  void doRender() override;
  QSGNode *doUpdatePaintNode(QSGNode *oldNode) override;
  void doInvalidateSceneGraph() override;

private:
  QPointF viewportToCanvas(const QPointF &vp) const;
  void reflectSelection(const PhSelectionModel::Selection &selection);
  void updateRuntimeRenderRequest();

  class PhScene2dViewNode;
  PhScene2dViewNode *_sceneNode = nullptr;

  PhScene2d *_scene2d = nullptr;
  PhNode2d *_selectedNode = nullptr;
  PhSelectionModel *_selection = nullptr;
  bool _pendingViewFit = false;

  std::shared_ptr<PhGizmoComponent2d> _gizmoComponent;
  std::shared_ptr<PhCanvasControllerComponent2d> _canvasController;
};
