#pragma once

#include <PhCameraControllerComponent3d.hpp>
#include <PhGizmoComponent3d.hpp>
#include <PhVector.hpp>
#include <QQuickItem>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>

class PhScene3d;
class PhNode3d;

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
  PhCameraControllerComponent3d *cameraController() const;

  class PhScene3dViewNode;
  PhScene3dViewNode *_node = nullptr;
  PhScene3d *_scene = nullptr;

  PhNode3d *_cameraNode = nullptr;
  std::shared_ptr<PhCameraControllerComponent3d> _cameraComponent;

  PhNode3d *_selectedNode = nullptr;
  std::shared_ptr<PhGizmoComponent3d> _gizmoComponent;
};
