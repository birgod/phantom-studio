#include "Widget.hpp"
#include <QDebug>
#include <QFile>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QWindow>
#include <rhi/qrhi.h>

#include <QThread>

// 四角形の頂点データ（位置とテクスチャ座標）
static float quadVertexData[] = {
    -1.0f, -1.0f, 0.0f, 1.0f, // 左下
    1.0f,  -1.0f, 1.0f, 1.0f, // 右下
    -1.0f, 1.0f,  0.0f, 0.0f, // 左上
    1.0f,  1.0f,  1.0f, 0.0f  // 右上
};

Widget::Widget(QWidget *parent) : QRhiWidget(parent) {

  setApi(QRhiWidget::Api::OpenGL);

  m_textureWidth = 640;
  m_textureHeight = 480;
}

Widget::~Widget() {
  cleanupResources();
  _engine.stop();
}

void Widget::setupTextureSharing() {
  // ここで必要であれば実装
}

void Widget::initialize(QRhiCommandBuffer *cb) {

  if (rhi() && rhi() != m_lastRhi) {
    cleanupResources();
    m_lastRhi = rhi();
  }

  // テクスチャの作成
  if (!m_rhiTexture) {
    m_rhiTexture.reset(rhi()->newTexture(
        QRhiTexture::RGBA8, QSize(m_textureWidth, m_textureHeight), 1,
        QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));

    if (!m_rhiTexture->create()) {
      qWarning() << "Failed to create QRhi texture";
      return;
    }

    QImage redImage(m_textureWidth, m_textureHeight, QImage::Format_RGBA8888);
    redImage.fill(QColor(0, 255, 255, 255));

    QRhiResourceUpdateBatch *resourceUpdates = rhi()->nextResourceUpdateBatch();
    resourceUpdates->uploadTexture(m_rhiTexture.get(), redImage);
    cb->resourceUpdate(resourceUpdates);
  }

  // 頂点バッファを作成
  if (!m_vertexBuffer) {
    m_vertexBuffer.reset(rhi()->newBuffer(QRhiBuffer::Immutable,
                                          QRhiBuffer::VertexBuffer,
                                          sizeof(quadVertexData)));
    if (!m_vertexBuffer->create()) {
      qWarning() << "Failed to create vertex buffer";
      return;
    }

    QRhiResourceUpdateBatch *resourceUpdates = rhi()->nextResourceUpdateBatch();
    resourceUpdates->uploadStaticBuffer(m_vertexBuffer.get(), quadVertexData);
    cb->resourceUpdate(resourceUpdates);
  }

  // サンプラーを作成
  if (!m_sampler) {
    m_sampler.reset(rhi()->newSampler(
        QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
        QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    if (!m_sampler->create()) {
      qWarning() << "Failed to create sampler";
      return;
    }
  }

  // シェーダーリソースバインディングを作成
  // 先にテクスチャとサンプラーが作成されていることを確認
  if (m_rhiTexture && m_sampler && !m_shaderBindings) {
    m_shaderBindings.reset(rhi()->newShaderResourceBindings());

    QRhiShaderResourceBinding binding =
        QRhiShaderResourceBinding::sampledTexture(
            0, QRhiShaderResourceBinding::FragmentStage, m_rhiTexture.get(),
            m_sampler.get());

    m_shaderBindings->setBindings({binding});

    if (!m_shaderBindings->create()) {
      qWarning() << "Failed to create shader resource bindings";
      return;
    }
  }

  // パイプラインを作成 - シェーダーバインディングが有効であることを確認
  if (m_shaderBindings && !m_pipeline) {
    // コンパイル済みのシェーダーをファイルからロード
    QFile vertFile(":/shaders/texture.vert.qsb");
    QFile fragFile(":/shaders/texture.frag.qsb");

    if (!vertFile.open(QIODevice::ReadOnly)) {
      qWarning() << "Failed to open vertex shader:" << vertFile.errorString();
      return;
    }

    if (!fragFile.open(QIODevice::ReadOnly)) {
      qWarning() << "Failed to open fragment shader:" << fragFile.errorString();
      return;
    }

    QShader vertexShader = QShader::fromSerialized(vertFile.readAll());
    QShader fragmentShader = QShader::fromSerialized(fragFile.readAll());

    if (!vertexShader.isValid()) {
      qWarning() << "Invalid vertex shader";
      return;
    }

    if (!fragmentShader.isValid()) {
      qWarning() << "Invalid fragment shader";
      return;
    }

    m_pipeline.reset(rhi()->newGraphicsPipeline());
    m_pipeline->setShaderStages({{QRhiShaderStage::Vertex, vertexShader},
                                 {QRhiShaderStage::Fragment, fragmentShader}});

    // 頂点入力レイアウトを設定
    QRhiVertexInputLayout inputLayout;
    inputLayout.setBindings({{4 * sizeof(float)}});
    inputLayout.setAttributes(
        {{0, 0, QRhiVertexInputAttribute::Float2, 0},
         {0, 1, QRhiVertexInputAttribute::Float2, 2 * sizeof(float)}});

    m_pipeline->setTopology(QRhiGraphicsPipeline::TriangleStrip);
    m_pipeline->setVertexInputLayout(inputLayout);
    m_pipeline->setShaderResourceBindings(m_shaderBindings.get());

    // レンダーターゲットが有効であることを確認
    if (renderTarget() && renderTarget()->renderPassDescriptor()) {
      m_pipeline->setRenderPassDescriptor(
          renderTarget()->renderPassDescriptor());

      if (!m_pipeline->create()) {
        qWarning() << "Failed to create graphics pipeline";
        return;
      }
    } else {
      qWarning() << "Invalid render target or render pass descriptor";
      return;
    }
  }

  rhi()->makeThreadLocalNativeContextCurrent();
}

void Widget::render(QRhiCommandBuffer *cb) {

  qDebug() << "render!";

  // すべてのリソースが有効であることを確認
  if (!m_pipeline || !m_vertexBuffer || !m_rhiTexture || !m_shaderBindings) {
    qWarning() << "Missing resources for rendering";
    return;
  }

  rhi()->makeThreadLocalNativeContextCurrent();

  if (!_engine.isRunning()) {
    quint64 textureHandle = m_rhiTexture->nativeTexture().object;
    qDebug() << windowHandle()->winId();
    qDebug() << textureHandle;
    qDebug() << QOpenGLContext::currentContext()->handle();

    _bgfxContext = new QOpenGLContext();
    _bgfxContext->setFormat(QSurfaceFormat::defaultFormat());
    _bgfxContext->setShareContext(QOpenGLContext::currentContext());
    if (!_bgfxContext->create()) {
      qWarning() << "Failed to create shared OpenGL context";
      return;
    }

    QOpenGLFunctions *f = _bgfxContext->functions();

    // OpenGL情報を出力
    qDebug() << "OpenGL Vendor:"
             << reinterpret_cast<const char *>(f->glGetString(GL_VENDOR));
    qDebug() << "OpenGL Renderer:"
             << reinterpret_cast<const char *>(f->glGetString(GL_RENDERER));
    qDebug() << "OpenGL Version:"
             << reinterpret_cast<const char *>(f->glGetString(GL_VERSION));

    // 最大テクスチャサイズをOpenGLから直接取得
    GLint maxSize;
    f->glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
    qDebug() << "OpenGL Max Texture Size:" << maxSize;
    _engine.start(reinterpret_cast<void *>(windowHandle()->winId()),
                  textureHandle,
                  reinterpret_cast<void *>(_bgfxContext->handle()));
  }

  QRhiResourceUpdateBatch *resourceUpdates = rhi()->nextResourceUpdateBatch();
  const QColor clearColor = QColor::fromRgbF(0.0f, 0.0f, 0.0f, 1.0f);

  // レンダーターゲットが有効であることを確認
  if (!renderTarget()) {
    qWarning() << "Invalid render target";
    return;
  }

  cb->beginPass(renderTarget(), clearColor, {1.0f, 0}, resourceUpdates);
  cb->setGraphicsPipeline(m_pipeline.get());

  // カラーテクスチャとそのサイズが有効であることを確認
  if (colorTexture() && colorTexture()->pixelSize().isValid()) {
    cb->setViewport(QRhiViewport(0, 0, colorTexture()->pixelSize().width(),
                                 colorTexture()->pixelSize().height()));
  } else {
    cb->setViewport(QRhiViewport(0, 0, m_textureWidth, m_textureHeight));
  }

  cb->setShaderResources(m_shaderBindings.get());

  const QRhiCommandBuffer::VertexInput vertexBindings[] = {
      {m_vertexBuffer.get(), 0}};
  cb->setVertexInput(0, 1, vertexBindings);

  // 四角形を描画
  cb->draw(4);

  cb->endPass();
}

void Widget::cleanupResources() {
  // リソースの解放順序に注意
  m_pipeline.reset();
  m_shaderBindings.reset();
  m_sampler.reset();
  m_vertexBuffer.reset();
  m_rhiTexture.reset();
}
