#pragma once

#include <PhGizmoRenderer.hpp>
#include <PhVector.hpp>
#include <PhQuaternion.hpp>
#include <QPointF>
#include <QQuickItem>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>

class PhScene3d;
class PhNode3d;
class PhEditorCameraController;

class PhScene3dView : public QQuickItem {
  Q_OBJECT
  QML_NAMED_ELEMENT(PhScene3dView)
  Q_PROPERTY(int gizmoMode READ gizmoMode WRITE setGizmoMode NOTIFY gizmoModeChanged)

public:
  explicit PhScene3dView(QQuickItem *parent = nullptr);
  virtual ~PhScene3dView() override;

  void setScene(PhScene3d *scene);
  void setCameraNode(PhNode3d *node);
  void setTargetPosition(const PhVector3f &pos);
  void setSelectedNode(PhNode3d *node);

  int gizmoMode() const;
  void setGizmoMode(int mode);

signals:
  void gizmoModeChanged();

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

  std::pair<PhVector3f, PhVector3f> computeRay(const QPointF &screenPos) const;

  class PhScene3dViewNode;
  PhScene3dViewNode *_node = nullptr;
  PhScene3d *_scene = nullptr;
  PhEditorCameraController *_cameraController = nullptr;

  PhNode3d *_selectedNode = nullptr;

  // Gizmo drag state (shared across modes)
  int _gizmoDragAxis = -1;

  // Translate
  PhVector3f _gizmoDragNodeStart;   // local position at drag start
  PhVector3f _gizmoDragWorldStart;  // world position at drag start
  float _gizmoDragParamStart = 0.0f;

  // Rotate
  PhQuaternionf _gizmoDragRotStart;
  float _gizmoDragAngleLast = 0.0f;
  float _gizmoDragAngleAccum = 0.0f;

  // Scale
  PhVector3f _gizmoDragScaleStart;
  float _gizmoDragWorldScale = 1.0f;
};
