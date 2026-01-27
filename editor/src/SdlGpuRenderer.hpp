#pragma once

#include <QQuickItem>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>
#include <memory>

class PhGpuDevice;
class PhGpuTexture;
class PhGpuBuffer;
class PhGpuShader;
class PhGpuPipeline;

class SdlGpuRenderer : public QQuickItem {
  Q_OBJECT
  Q_PROPERTY(int viewId READ viewId WRITE setViewId NOTIFY viewIdChanged)
  QML_NAMED_ELEMENT(SdlGpuRenderer)

public:
  explicit SdlGpuRenderer(QQuickItem *parent = nullptr);
  virtual ~SdlGpuRenderer() override;

  int viewId() const { return m_viewId; }
  void setViewId(int viewId);

  // Global initialization/shutdown
  static bool initializeGraphics();
  static void shutdownGraphics();
  static PhGpuDevice *device();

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

class SdlGpuRenderer::SdlGpuNode : public QSGTextureProvider,
                                   public QSGSimpleTextureNode {
  Q_OBJECT

public:
  SdlGpuNode(int viewId, QQuickItem *item);
  ~SdlGpuNode() override;

  QSGTexture *texture() const override;
  void sync();
  void render();

private:
  void createRenderTarget(int width, int height);
  void cleanupRenderTarget();
  void initializeTriangle();

  QQuickItem *m_item;
  QQuickWindow *m_window;
  QSize m_size;
  qreal m_dpr = 1.0;
  int m_viewId;

  // SDL_GPU resources
  std::unique_ptr<PhGpuTexture> m_colorTexture;
  std::unique_ptr<PhGpuBuffer> m_vertexBuffer;
  std::unique_ptr<PhGpuShader> m_shader;
  std::unique_ptr<PhGpuPipeline> m_pipeline;

  // CPU transfer resources
  QByteArray m_cpuBuffer;
  QImage m_cpuImage;

  // Qt resources
  QSGTexture *m_qsgTexture = nullptr;
};
