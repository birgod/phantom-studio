#include "BgfxRenderer.hpp"
#include <QDebug>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <rhi/qrhi.h>

bool BgfxRenderer::s_initialized = false;
QQuickWindow *BgfxRenderer::s_window = nullptr;

BgfxRenderer::BgfxRenderer(QQuickItem *parent) : QQuickItem(parent) {
  setFlag(QQuickItem::ItemHasContents, true);
  connect(this, &BgfxRenderer::windowChanged, this, [this]() {
    if (window() && !s_initialized) {
      s_window = window();
      connect(
          window(), &QQuickWindow::beforeFrameBegin, this,
          []() { BgfxRenderer::initializeBgfx(s_window); },
          Qt::DirectConnection);
      connect(window(), &QQuickWindow::beforeRenderPassRecording, this,
              &BgfxRenderer::renderFrame, Qt::DirectConnection);
    }
  });
}

BgfxRenderer::~BgfxRenderer() { releaseResources(); }

void BgfxRenderer::setViewId(uint16_t viewId) {
  if (m_viewId == viewId)
    return;
  m_viewId = viewId;
  emit viewIdChanged();
  update();
}

void BgfxRenderer::initializeBgfx(QQuickWindow *window) {
  if (s_initialized)
    return;

  QSGRendererInterface *rif = window->rendererInterface();

  bgfx::Init init;
  init.resolution.width = window->width() * window->devicePixelRatio();
  init.resolution.height = window->height() * window->devicePixelRatio();
  init.resolution.reset = BGFX_RESET_NONE;

  // プラットフォーム固有の設定
  switch (rif->graphicsApi()) {
#ifdef _WIN32
  case QSGRendererInterface::Direct3D11Rhi:
    void *device =
        rif->getResource(window, QSGRendererInterface::DeviceResource);
    init.type = bgfx::RendererType::Direct3D11;
    init.platformData.context = device;
    break;
#endif
#ifdef __APPLE__
  case QSGRendererInterface::MetalRhi:
    void *device =
        rif->getResource(window, QSGRendererInterface::DeviceResource);
    init.type = bgfx::RendererType::Metal;
    init.platformData.context = device;
    break;
#endif
  case QSGRendererInterface::OpenGLRhi:
    init.type = bgfx::RendererType::OpenGL;
    init.platformData.nwh = nullptr;
    init.platformData.ndt = reinterpret_cast<void *>(window->winId());
    init.platformData.context =
        rif->getResource(window, QSGRendererInterface::OpenGLContextResource);
    init.platformData.type = bgfx::NativeWindowHandleType::Wayland;
    break;
  default:
    qWarning() << "Unsupported graphics API";
    return;
  }

  if (bgfx::init(init)) {
    s_initialized = true;
    qDebug() << "Bgfx initialized successfully";
  } else {
    qWarning() << "Failed to initialize bgfx";
  }
}

void BgfxRenderer::renderFrame() {
  if (!s_initialized)
    return;

  s_window->beginExternalCommands();

  // 各ビューに対して赤色でクリア
  for (uint16_t viewId = 0; viewId < 256; ++viewId) {
    bgfx::setViewClear(viewId, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0xff0000ff,
                       1.0f, 0);
    bgfx::touch(viewId);
  }

  bgfx::frame();

  s_window->endExternalCommands();
}

void BgfxRenderer::shutdown() {
  if (s_initialized) {
    bgfx::shutdown();
    s_initialized = false;
  }
}

QSGNode *BgfxRenderer::updatePaintNode(QSGNode *oldNode,
                                       UpdatePaintNodeData *) {
  if (!s_initialized)
    return oldNode;

  BgfxNode *node = static_cast<BgfxNode *>(oldNode);
  const QSize size = boundingRect().size().toSize();

  if (size.width() <= 0 || size.height() <= 0) {
    delete node;
    return nullptr;
  }

  if (!node) {
    node = new BgfxNode(m_viewId, this);
    m_node.reset(node);
  }

  node->sync();
  return node;
}

void BgfxRenderer::geometryChange(const QRectF &newGeometry,
                                  const QRectF &oldGeometry) {
  QQuickItem::geometryChange(newGeometry, oldGeometry);
  if (newGeometry.size() != oldGeometry.size()) {
    update();
  }
}

void BgfxRenderer::invalidateSceneGraph() { m_node.reset(); }

void BgfxRenderer::releaseResources() { m_node.reset(); }

// BgfxNode implementation
BgfxRenderer::BgfxNode::BgfxNode(uint16_t viewId, QQuickItem *item)
    : m_item(item), m_viewId(viewId) {
  m_window = item->window();
}

BgfxRenderer::BgfxNode::~BgfxNode() {
  if (bgfx::isValid(m_framebuffer)) {
    bgfx::destroy(m_framebuffer);
  }
  if (bgfx::isValid(m_colorTexture)) {
    bgfx::destroy(m_colorTexture);
  }
  if (bgfx::isValid(m_depthTexture)) {
    bgfx::destroy(m_depthTexture);
  }

  bgfx::shutdown();
}

QSGTexture *BgfxRenderer::BgfxNode::texture() const {
  return QSGSimpleTextureNode::texture();
}

void BgfxRenderer::BgfxNode::sync() {
  m_dpr = m_window->effectiveDevicePixelRatio();
  const QSize newSize =
      (QSizeF(m_item->width(), m_item->height()) * m_dpr).toSize();

  if (newSize == m_size && texture())
    return;

  m_size = newSize;
  const uint16_t width = static_cast<uint16_t>(m_size.width());
  const uint16_t height = static_cast<uint16_t>(m_size.height());

  // 既存のリソースをクリーンアップ
  if (texture()) {
    texture()->deleteLater();
  }
  if (bgfx::isValid(m_framebuffer)) {
    bgfx::destroy(m_framebuffer);
  }
  if (bgfx::isValid(m_colorTexture)) {
    bgfx::destroy(m_colorTexture);
  }
  if (bgfx::isValid(m_depthTexture)) {
    bgfx::destroy(m_depthTexture);
  }

  // 新しいテクスチャを作成
  m_colorTexture = bgfx::createTexture2D(
      width, height, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT);
  m_depthTexture = bgfx::createTexture2D(
      width, height, false, 1, bgfx::TextureFormat::D24S8, BGFX_TEXTURE_RT);

  // QSGTextureを作成
  QSGTexture *qsgTexture = nullptr;

  if (!qsgTexture) {

    auto rhi = m_window->rhi();
    QRhiTexture *rhiTexture = rhi->newTexture(
        QRhiTexture::RGBA8, QSize(width, height), 1,
        QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource);
    rhiTexture->create();

    qsgTexture = m_window->createTextureFromRhiTexture(rhiTexture);

    if (qsgTexture) {
      // QSGTextureからネイティブOpenGLハンドルを取得
      auto nativeTexture = qsgTexture->rhiTexture();
      if (nativeTexture) {
        GLuint textureId = nativeTexture->nativeTexture().object;
        bgfx::frame();
        // bgfxテクスチャとOpenGLテクスチャを関連付け
        uintptr_t result = bgfx::overrideInternal(
            m_colorTexture, static_cast<uintptr_t>(textureId));
        qDebug() << "bgfx overrideInternal result:" << result;

        qDebug() << "OpenGL texture created successfully, ID:" << textureId;
      } else {
        qWarning() << "Failed to get native OpenGL texture interface";
        qsgTexture->deleteLater();
        qsgTexture = nullptr;
      }
    } else {
      qWarning() << "Failed to create QSGTexture";
    }
  }

  if (qsgTexture) {
    setTexture(qsgTexture);

    // フレームバッファを作成
    bgfx::TextureHandle attachments[] = {m_colorTexture, m_depthTexture};
    m_framebuffer = bgfx::createFrameBuffer(2, attachments, false);

    // ビューの設定
    bgfx::setViewFrameBuffer(m_viewId, m_framebuffer);
    bgfx::setViewRect(m_viewId, 0, 0, width, height);
    bgfx::setViewClear(m_viewId, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH,
                       0xff0000ff, 1.0f, 0);

    setRect(m_item->boundingRect());
    setTextureCoordinatesTransform(QSGSimpleTextureNode::NoTransform);
    setFiltering(QSGTexture::Linear);
  }
}

#include "BgfxRenderer.moc"
