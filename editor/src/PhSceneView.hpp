#pragma once

#include <PhCursor.hpp>
#include <PhScene.hpp>
#include <QQuickItem>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>

class PhSceneView : public QQuickItem {
  Q_OBJECT

public:
  explicit PhSceneView(QQuickItem *parent = nullptr);
  ~PhSceneView() override;

  virtual void setScene(PhScene *scene);
  PhScene *baseScene() const { return _scene; }

protected:
  bool isTextureProvider() const override { return true; }
  QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override final;
  void geometryChange(const QRectF &newGeometry,
                      const QRectF &oldGeometry) override;
  void mousePressEvent(QMouseEvent *e) override;
  void mouseMoveEvent(QMouseEvent *e) override;
  void mouseReleaseEvent(QMouseEvent *e) override;
  void hoverEnterEvent(QHoverEvent *e) override;
  void hoverMoveEvent(QHoverEvent *e) override;
  void hoverLeaveEvent(QHoverEvent *e) override;
  void wheelEvent(QWheelEvent *e) override;

  virtual void onViewportResized(uint32_t w, uint32_t h) = 0;
  virtual void onHoverEntered() {}
  virtual void onHoverLeft() {}
  virtual void onHoverMoved(float x, float y) {}
  virtual void onAfterMousePress(QMouseEvent *e, bool consumed) {}
  virtual void onAfterMouseMove(QMouseEvent *e) {}
  virtual void onAfterMouseRelease(QMouseEvent *e) {}
  virtual void onAfterWheelScroll() {}
  virtual void onPreRender() {}
  virtual void doRender() = 0;
  virtual QSGNode *doUpdatePaintNode(QSGNode *oldNode) = 0;
  virtual void doInvalidateSceneGraph() = 0;

  static bool hasGpuDevice();

  // Maps an engine cursor intent to the equivalent Qt cursor.
  static Qt::CursorShape toQtCursor(PhCursorShape shape);

private slots:
  void handleWindowChanged(QQuickWindow *window);
  void handleBeforeRendering();
  void handleBeforeSynchronizing();
  void invalidateSceneGraph();

private:
  void releaseResources() override final;

  PhScene *_scene = nullptr;
};
