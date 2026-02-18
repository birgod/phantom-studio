#pragma once

#include <QQuickItem>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>

class PhModel3d;
class PhScene3d;
class PhNode3d;
class PhMaterial3d;

class SdlGpuRenderer : public QQuickItem {
  Q_OBJECT
  Q_PROPERTY(int viewId READ viewId WRITE setViewId NOTIFY viewIdChanged)
  QML_NAMED_ELEMENT(SdlGpuRenderer)

public:
  explicit SdlGpuRenderer(QQuickItem *parent = nullptr);
  virtual ~SdlGpuRenderer() override;

  int viewId() const { return m_viewId; }
  void setViewId(int viewId);

signals:
  void viewIdChanged();

protected:
  bool isTextureProvider() const override { return true; }
  QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override;
  void geometryChange(const QRectF &newGeometry,
                      const QRectF &oldGeometry) override;

private slots:
  void handleWindowChanged(QQuickWindow *window);
  void handleBeforeRendering();
  void handleBeforeSynchronizing();
  void invalidateSceneGraph();

private:
  void releaseResources() override;

  class SdlGpuNode;
  SdlGpuNode *m_node = nullptr;
  int m_viewId = 0;
};
