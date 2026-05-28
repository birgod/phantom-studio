#pragma once

#include <PhNode2d.hpp>
#include <QPointF>
#include <QQuickItem>
#include <QSGFlatColorMaterial>
#include <QSGGeometryNode>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>

class PhScene2d;

enum class GizmoHandle2d {
  None,
  Body,
  TL, TC, TR,
  ML, MR,
  BL, BC, BR,
  RotateHandle,
};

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
  void hoverMoveEvent(QHoverEvent *e) override;
  void wheelEvent(QWheelEvent *e) override;

private slots:
  void handleWindowChanged(QQuickWindow *window);
  void handleBeforeRendering();
  void handleBeforeSynchronizing();
  void invalidateSceneGraph();

private:
  void releaseResources() override;

  QPointF viewportToCanvas(const QPointF &viewportPos) const;
  QPointF canvasToViewport(const QPointF &canvasPos) const;

  PhNode2d *hitTest(const QPointF &canvasPos) const;

  struct GizmoHandlePositions {
    QPointF tl, tc, tr;
    QPointF ml, mr;
    QPointF bl, bc, br;
    QPointF rotHandle;
    bool valid = false;
  };

  GizmoHandlePositions computeGizmoHandles() const;
  GizmoHandle2d hitTestGizmo(const QPointF &viewportPos) const;
  Qt::CursorShape cursorForHandle(GizmoHandle2d handle) const;

  // Resize helpers: given canvas mouse pos, compute new size and position
  void applyResize(const QPointF &canvasMouse);

  class PhScene2dViewNode;
  class PhGizmoSGNode;

  PhScene2dViewNode *_sceneNode = nullptr;
  PhGizmoSGNode *_gizmoSGNode = nullptr;

  PhScene2d *_scene = nullptr;
  PhNode2d *_selectedNode = nullptr;

  float _viewZoom = 1.0f;
  QPointF _viewOffset{0.0f, 0.0f};

  // Pan drag state
  bool _panning = false;
  QPointF _panStartMouse;
  QPointF _panStartOffset;

  // Move drag state
  bool _movingNode = false;
  QPointF _moveDragStartMouse;
  QPointF _moveDragStartNodePos;

  // Rotate drag state
  bool _rotatingNode = false;
  float _rotateDragStartAngle = 0.0f;
  float _rotateDragStartNodeRot = 0.0f;
  QPointF _rotatePivotCanvas;

  // Resize drag state
  GizmoHandle2d _resizeHandle = GizmoHandle2d::None;
  QPointF _resizeFixedCanvas; // canvas pos of fixed opposite corner/edge
  PhVector2f _resizeDragStartSize;
  PhVector2f _resizeDragStartPos;
  float _resizeDragStartRot = 0.0f;
};
