#pragma once

#include <QQuickItem>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>
#include <bgfx/bgfx.h>
#include <bgfx/platform.h>
#include <memory>

class BgfxRenderer : public QQuickItem {
  Q_OBJECT
  Q_PROPERTY(int viewId READ viewId WRITE setViewId NOTIFY viewIdChanged)
  // QML_NAMED_ELEMENT(BgfxRenderer)

public:
  explicit BgfxRenderer(QQuickItem *parent = nullptr);
  virtual ~BgfxRenderer() override;

  uint16_t viewId() const { return m_viewId; }
  void setViewId(uint16_t viewId);

  static void initializeBgfx(QQuickWindow *window);
  static void renderFrame();
  static void shutdown();

signals:
  void viewIdChanged();

protected:
  bool isTextureProvider() const override { return true; }
  QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override;
  void geometryChange(const QRectF &newGeometry,
                      const QRectF &oldGeometry) override;

private slots:
  void invalidateSceneGraph();

private:
  void releaseResources() override;

  class BgfxNode;
  std::unique_ptr<BgfxNode> m_node;
  uint16_t m_viewId = 0;

  static bool s_initialized;
  static QQuickWindow *s_window;
};

class BgfxRenderer::BgfxNode : public QSGTextureProvider,
                               public QSGSimpleTextureNode {
  Q_OBJECT

public:
  BgfxNode(uint16_t viewId, QQuickItem *item);
  ~BgfxNode() override;

  QSGTexture *texture() const override;
  void sync();
  void render();

private:
  QQuickItem *m_item;
  QQuickWindow *m_window;
  QSize m_size;
  qreal m_dpr = 1.0;
  uint16_t m_viewId;

  bgfx::FrameBufferHandle m_framebuffer = BGFX_INVALID_HANDLE;
  bgfx::TextureHandle m_colorTexture = BGFX_INVALID_HANDLE;
  bgfx::TextureHandle m_depthTexture = BGFX_INVALID_HANDLE;
};
