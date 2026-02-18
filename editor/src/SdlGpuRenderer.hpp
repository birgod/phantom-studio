#pragma once

#include <QQuickItem>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>
#include <memory>
#include <vector>

class PhGpuDevice;
class PhGpuTexture;
class PhGpuShader;
class PhGpuPipeline;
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

  // Get device from PhGraphicsServer
  static PhGpuDevice *gpuDevice();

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

  QQuickItem *m_item;
  QQuickWindow *m_window;
  QSize m_size;
  qreal m_dpr = 1.0;
  int m_viewId;

  // SDL_GPU resources (using PhGpuTexture)
  std::unique_ptr<PhGpuTexture> m_renderTarget;

  // CPU transfer resources
  std::vector<uint8_t> m_cpuBuffer;
  QImage m_cpuImage;

  // Qt resources
  QSGTexture *m_qsgTexture = nullptr;

  // 3D model rendering resources
  std::shared_ptr<PhModel3d> m_model;
  std::unique_ptr<PhGpuShader> m_shader;
  std::shared_ptr<PhGpuPipeline> m_pipeline; // shared with PhMaterial3d

  // Scene 3d (declare nodes before scene for correct RAII destruction order)
  std::unique_ptr<PhNode3d> m_cameraNode;
  std::unique_ptr<PhNode3d> m_modelNode;
  std::shared_ptr<PhMaterial3d> m_material;
  std::unique_ptr<PhScene3d> m_scene3d; // destroyed first (scene root has raw pointers to nodes)
};
