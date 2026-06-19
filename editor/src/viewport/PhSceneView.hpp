#pragma once

#include <PhCursor.hpp>
#include <PhScene.hpp>
#include <PhSceneRuntime.hpp>
#include <QQuickItem>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>
#include <functional>
#include <memory>
#include <string>

class PhSceneView : public QQuickItem {
  Q_OBJECT

public:
  explicit PhSceneView(QQuickItem *parent = nullptr);
  ~PhSceneView() override;

  virtual void clearScene();
  void setRuntime(std::shared_ptr<PhSceneRuntime> runtime);
  const std::string &baseSceneId() const { return _sceneId; }
  bool hasScene() const { return !_sceneId.empty(); }
  uint64_t viewportId() const { return _viewportId; }

protected:
  bool isTextureProvider() const override { return true; }
  QSGNode *updatePaintNode(QSGNode *oldNode,
                           UpdatePaintNodeData *) override final;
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
  virtual void onAfterMousePress(const PhMouseButtonEvent &event,
                                 bool consumed) {}
  virtual void onAfterMouseMove() {}
  virtual void onAfterMouseRelease(const PhMouseButtonEvent &event) {}
  virtual void onAfterWheelScroll() {}
  virtual void onPreRender() {}
  virtual void doRender() = 0;
  virtual QSGNode *doUpdatePaintNode(QSGNode *oldNode) = 0;
  virtual void doInvalidateSceneGraph() = 0;

  static bool hasGpuDevice();

  // Maps an engine cursor intent to the equivalent Qt cursor.
  static Qt::CursorShape toQtCursor(PhCursorShape shape);

  void postSceneTask(std::function<void(PhScene &)> task);
  bool runSceneTask(std::function<void(PhScene &)> task);
  void setSceneId(std::string sceneId);
  void setRuntimeRenderRequest(PhSceneRenderRequest request);
  std::shared_ptr<const PhSceneRenderFrame> latestRuntimeFrame() const;
  virtual void onRuntimeChanged() {}

private slots:
  void handleWindowChanged(QQuickWindow *window);
  void handleBeforeRendering();
  void handleBeforeSynchronizing();
  void invalidateSceneGraph();

private:
  void postViewportEvent(PhEvent event,
                         std::function<void(bool)> completion = {});
  void releaseResources() override final;

  std::string _sceneId;
  std::shared_ptr<PhSceneRuntime> _runtime;
  uint64_t _viewportId = 0;
};
