#pragma once

#include <PhNode2d.hpp>
#include <QPointF>
#include <QQuickItem>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>

class PhScene2d;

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
  void wheelEvent(QWheelEvent *e) override;

private slots:
  void handleWindowChanged(QQuickWindow *window);
  void handleBeforeRendering();
  void handleBeforeSynchronizing();
  void invalidateSceneGraph();

private:
  void releaseResources() override;

  // Convert viewport pixel position to canvas space
  QPointF viewportToCanvas(const QPointF &viewportPos) const;

  // Hit test: returns topmost node at canvas pos, nullptr if none
  PhNode2d *hitTest(const QPointF &canvasPos) const;

  class PhScene2dViewNode;
  PhScene2dViewNode *_node = nullptr;

  PhScene2d *_scene = nullptr;
  PhNode2d *_selectedNode = nullptr;

  float _viewZoom = 1.0f;
  QPointF _viewOffset{0.0f, 0.0f}; // pan offset in viewport pixels

  // Pan drag state
  bool _panning = false;
  QPointF _panStartMouse;
  QPointF _panStartOffset;

  // Node drag state
  bool _draggingNode = false;
  QPointF _dragStartMouse;   // canvas space
  QPointF _dragStartNodePos; // node position at drag start
};
