#pragma once

#include <PhCanvasControllerComponent2d.hpp>
#include <PhGizmoComponent2d.hpp>
#include <QQuickItem>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>

class PhScene2d;
class PhNode2d;

class PhScene2dView : public QQuickItem {
  Q_OBJECT
  QML_NAMED_ELEMENT(PhScene2dView)
  Q_PROPERTY(float viewZoom READ viewZoom NOTIFY viewChanged)
  Q_PROPERTY(QPointF viewOffset READ viewOffset NOTIFY viewChanged)

public:
  explicit PhScene2dView(QQuickItem *parent = nullptr);
  ~PhScene2dView() override;

  void setScene(PhScene2d *scene);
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
  bool isTextureProvider() const override { return true; }
  QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override;
  void geometryChange(const QRectF &newGeometry,
                      const QRectF &oldGeometry) override;
  void mousePressEvent(QMouseEvent *e) override;
  void mouseMoveEvent(QMouseEvent *e) override;
  void mouseReleaseEvent(QMouseEvent *e) override;
  void hoverEnterEvent(QHoverEvent *e) override;
  void hoverMoveEvent(QHoverEvent *e) override;
  void hoverLeaveEvent(QHoverEvent *e) override;
  void wheelEvent(QWheelEvent *e) override;

private slots:
  void handleWindowChanged(QQuickWindow *window);
  void handleBeforeRendering();
  void handleBeforeSynchronizing();
  void invalidateSceneGraph();

private:
  void releaseResources() override;

  QPointF viewportToCanvas(const QPointF &vp) const;
  PhNode2d *hitTestNodes(const QPointF &canvasPos) const;
  Qt::CursorShape cursorForHandle(GizmoHandle2d h) const;

  class PhScene2dViewNode;
  PhScene2dViewNode *_sceneNode = nullptr;

  PhScene2d *_scene = nullptr;
  PhNode2d *_selectedNode = nullptr;

  std::shared_ptr<PhGizmoComponent2d> _gizmoComponent;
  std::shared_ptr<PhCanvasControllerComponent2d> _canvasController;
};
