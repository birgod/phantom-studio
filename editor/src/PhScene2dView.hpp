#pragma once

#include "PhSceneView.hpp"
#include <PhCanvasControllerComponent2d.hpp>
#include <PhGizmoComponent2d.hpp>
#include <PhNode2d.hpp> // complete type: used by value in the nodeSelected signal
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

  float viewZoom() const;
  QPointF viewOffset() const;

  Q_INVOKABLE void resetView();
  Q_INVOKABLE void dropAsset(const QString &assetPath, qreal viewportX,
                             qreal viewportY);

signals:
  void viewChanged();
  void nodeSelected(PhNode2d *node);

protected:
  void setScene(PhScene *scene) override;
  void onViewportResized(uint32_t w, uint32_t h) override;
  void onHoverEntered() override;
  void onHoverLeft() override;
  void onHoverMoved(float x, float y) override;
  void onAfterMousePress(QMouseEvent *e, bool consumed) override;
  void onAfterMouseMove(QMouseEvent *e) override;
  void onAfterMouseRelease(QMouseEvent *e) override;
  void onAfterWheelScroll() override;
  void onPreRender() override;
  void doRender() override;
  QSGNode *doUpdatePaintNode(QSGNode *oldNode) override;
  void doInvalidateSceneGraph() override;

private:
  QPointF viewportToCanvas(const QPointF &vp) const;
  PhNode2d *hitTestNodes(const QPointF &canvasPos) const;
  Qt::CursorShape cursorForHandle(GizmoHandle2d h) const;

  class PhScene2dViewNode;
  PhScene2dViewNode *_sceneNode = nullptr;

  PhScene2d *_scene2d = nullptr;
  PhNode2d *_selectedNode = nullptr;

  std::shared_ptr<PhGizmoComponent2d> _gizmoComponent;
  std::shared_ptr<PhCanvasControllerComponent2d> _canvasController;
};
