#pragma once

#include <PhVector.hpp>
#include <QQuickItem>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>

class PhScene3d;
class PhNode3d;
class PhEditorCameraController;

class PhScene3dView : public QQuickItem {
  Q_OBJECT
  QML_NAMED_ELEMENT(PhScene3dView)

public:
  explicit PhScene3dView(QQuickItem *parent = nullptr);
  virtual ~PhScene3dView() override;

  void setScene(PhScene3d *scene);
  void setCameraNode(PhNode3d *node);
  void setTargetPosition(const PhVector3f &pos);
  void setSelectedNode(PhNode3d *node);

signals:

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

  std::pair<PhVector3f, PhVector3f> computeRay(const QPointF &screenPos) const;

  class PhScene3dViewNode;
  PhScene3dViewNode *_node = nullptr;
  PhScene3d *_scene = nullptr;
  PhEditorCameraController *_cameraController = nullptr;

  PhNode3d *_selectedNode = nullptr;

  // Gizmo drag state
  int _gizmoDragAxis = -1;
  PhVector3f _gizmoDragNodeStart;  // local position at drag start (for command)
  PhVector3f _gizmoDragWorldStart; // world position at drag start (for math)
  float _gizmoDragParamStart = 0.0f;
};
