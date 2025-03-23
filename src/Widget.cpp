#include "Widget.hpp"
#include <QDebug>
#include <QFile>
#include <QMatrix4x4>
#include <rhi/qrhi.h>

// 四角形の頂点データ（位置とテクスチャ座標）
static float quadVertexData[] = {
    -1.0f, -1.0f, 0.0f, 1.0f, // 左下
    1.0f,  -1.0f, 1.0f, 1.0f, // 右下
    -1.0f, 1.0f,  0.0f, 0.0f, // 左上
    1.0f,  1.0f,  1.0f, 0.0f  // 右上
};

Widget::Widget(QWidget *parent) : QRhiWidget(parent) {
  setApi(QRhiWidget::Api::Vulkan);
}

Widget::~Widget() { releaseResources(); }

void Widget::initialize(QRhiCommandBuffer *cb) {
  if (rhi() && m_redTexture && rhi() != m_lastRhi) {
    releaseResources();
  }

  m_lastRhi = rhi();

  // テクスチャを作成
  if (!m_redTexture) {
    const int textureWidth = 640;
    const int textureHeight = 480;

    m_redTexture.reset(rhi()->newTexture(
        QRhiTexture::RGBA8, QSize(textureWidth, textureHeight), 1,
        QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));

    if (!m_redTexture->create()) {
      qWarning() << "Failed to create texture";
      return;
    }

    // 赤で塗りつぶしたイメージを作成
    QImage redImage(textureWidth, textureHeight, QImage::Format_RGBA8888);
    redImage.fill(QColor(0, 255, 255, 255));

    // テクスチャにイメージをアップロード
    QRhiResourceUpdateBatch *resourceUpdates = rhi()->nextResourceUpdateBatch();
    resourceUpdates->uploadTexture(m_redTexture.get(), redImage);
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
  if (!m_shaderBindings) {
    m_shaderBindings.reset(rhi()->newShaderResourceBindings());
    m_shaderBindings->setBindings({QRhiShaderResourceBinding::sampledTexture(
        0, QRhiShaderResourceBinding::FragmentStage, m_redTexture.get(),
        m_sampler.get())});

    if (!m_shaderBindings->create()) {
      qWarning() << "Failed to create shader resource bindings";
      return;
    }
  }

  // パイプラインを作成
  if (!m_pipeline) {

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
    m_pipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());

    if (!m_pipeline->create()) {
      qWarning() << "Failed to create graphics pipeline";
      return;
    }
  }
}

void Widget::render(QRhiCommandBuffer *cb) {
  if (!m_pipeline || !m_vertexBuffer || !m_redTexture) {
    return;
  }

  QRhiResourceUpdateBatch *resourceUpdates = rhi()->nextResourceUpdateBatch();

  const QColor clearColor = QColor::fromRgbF(0.0f, 0.0f, 0.0f, 1.0f);
  cb->beginPass(renderTarget(), clearColor, {1.0f, 0}, resourceUpdates);

  cb->setGraphicsPipeline(m_pipeline.get());
  cb->setViewport(QRhiViewport(0, 0, colorTexture()->pixelSize().width(),
                               colorTexture()->pixelSize().height()));
  cb->setShaderResources(m_shaderBindings.get());

  const QRhiCommandBuffer::VertexInput vertexBindings[] = {
      {m_vertexBuffer.get(), 0}};
  cb->setVertexInput(0, 1, vertexBindings);

  cb->draw(4);

  cb->endPass();
}

void Widget::releaseResources() {
  m_pipeline.reset();
  m_shaderBindings.reset();
  m_sampler.reset();
  m_vertexBuffer.reset();
  m_redTexture.reset();
}
