#include "SdlGpuRenderer.hpp"
#include <PhByteArray.hpp>
#include <PhEngine.hpp>
#include <PhGpuBuffer.hpp>
#include <PhGpuCommandBuffer.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuPipeline.hpp>
#include <PhGpuShader.hpp>
#include <PhGpuTexture.hpp>
#include <PhGraphicsServer.hpp>
#include <QQuickWindow>

SdlGpuRenderer::SdlGpuRenderer(QQuickItem *parent) : QQuickItem(parent) {
  setFlag(QQuickItem::ItemHasContents, true);
  connect(this, &QQuickItem::windowChanged, this,
          &SdlGpuRenderer::handleWindowChanged);
}

SdlGpuRenderer::~SdlGpuRenderer() { releaseResources(); }

void SdlGpuRenderer::setViewId(int viewId) {
  if (m_viewId == viewId) {
    return;
  }
  m_viewId = viewId;
  emit viewIdChanged();
  update();
}

PhGpuDevice *SdlGpuRenderer::gpuDevice() {
  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
  if (gs) {
    return gs->getDevice();
  }
  return nullptr;
}

void SdlGpuRenderer::handleWindowChanged(QQuickWindow *window) {
  if (!window) {
    return;
  }

  connect(window, &QQuickWindow::beforeSynchronizing, this,
          &SdlGpuRenderer::handleBeforeSynchronizing, Qt::DirectConnection);
  connect(window, &QQuickWindow::beforeRendering, this,
          &SdlGpuRenderer::handleBeforeRendering, Qt::DirectConnection);
  connect(window, &QQuickWindow::sceneGraphInvalidated, this,
          &SdlGpuRenderer::invalidateSceneGraph, Qt::DirectConnection);
}

void SdlGpuRenderer::handleBeforeSynchronizing() {
  // Called on render thread before scene graph sync
}

void SdlGpuRenderer::handleBeforeRendering() {
  if (!gpuDevice() || !m_node) {
    return;
  }

  // Render to our offscreen texture
  window()->beginExternalCommands();
  m_node->render();
  window()->endExternalCommands();
}

QSGNode *SdlGpuRenderer::updatePaintNode(QSGNode *oldNode,
                                         UpdatePaintNodeData *) {
  if (!gpuDevice()) {
    return oldNode;
  }

  SdlGpuNode *node = static_cast<SdlGpuNode *>(oldNode);
  const QSize size = boundingRect().size().toSize();

  if (size.width() <= 0 || size.height() <= 0) {
    delete node;
    m_node = nullptr;
    return nullptr;
  }

  if (!node) {
    node = new SdlGpuNode(m_viewId, this);
    m_node = node;
  }

  node->sync();
  return node;
}

void SdlGpuRenderer::geometryChange(const QRectF &newGeometry,
                                    const QRectF &oldGeometry) {
  QQuickItem::geometryChange(newGeometry, oldGeometry);
  if (newGeometry.size() != oldGeometry.size()) {
    update();
  }
}

void SdlGpuRenderer::invalidateSceneGraph() {
  m_node = nullptr; // Node is deleted by scene graph
}

void SdlGpuRenderer::releaseResources() {
  // Node is owned by scene graph, don't delete here
  m_node = nullptr;
}

// ============================================================================
// SdlGpuNode implementation
// ============================================================================

SdlGpuRenderer::SdlGpuNode::SdlGpuNode(int viewId, QQuickItem *item)
    : m_item(item), m_viewId(viewId) {
  m_window = item->window();
}

SdlGpuRenderer::SdlGpuNode::~SdlGpuNode() { cleanupRenderTarget(); }

QSGTexture *SdlGpuRenderer::SdlGpuNode::texture() const {
  return QSGSimpleTextureNode::texture();
}

void SdlGpuRenderer::SdlGpuNode::sync() {
  m_dpr = m_window->effectiveDevicePixelRatio();
  const QSize newSize =
      (QSizeF(m_item->width(), m_item->height()) * m_dpr).toSize();

  if (newSize == m_size && m_qsgTexture) {
    return;
  }

  m_size = newSize;
  createRenderTarget(m_size.width(), m_size.height());
  setRect(m_item->boundingRect());
}

void SdlGpuRenderer::SdlGpuNode::render() {
  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
  if (!gs || !gs->getDevice() || !m_renderTarget || !m_renderTarget->isValid() ||
      m_cpuBuffer.empty()) {
    return;
  }

  auto *gpuDevice = gs->getDevice();

  typedef struct {
    float position[3];
    float color[4];
  } Vertex;

  static const Vertex triangle_vertices[] = {
      {{0.0f, 0.5f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
      {{0.5f, -0.5f, 0.0f}, {0.0f, 1.0f, 0.0f, 1.0f}},
      {{-0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f, 1.0f}},
  };

  // Load shaders
  auto shader = gpuDevice->createShaderFromSpirvFiles(
      "../bin/shader/basic.vert.spv", "../bin/shader/basic.frag.spv");
  if (!shader || !shader->isValid()) {
    return;
  }

  // Vertex buffer
  PhGpuBufferDesc bufferDesc;
  bufferDesc.type = PhGpuBufferType::Vertex;
  bufferDesc.usage = PhGpuBufferUsage::Static;
  bufferDesc.size = sizeof(triangle_vertices);

  PhByteArray vertexData(reinterpret_cast<const uint8_t *>(triangle_vertices),
                         sizeof(triangle_vertices));
  auto vertexBuffer = gpuDevice->createBuffer(bufferDesc, vertexData);

  if (!vertexBuffer || !vertexBuffer->isValid()) {
    return;
  }

  // Pipeline
  PhGpuGraphicsPipelineDesc pipelineDesc;
  pipelineDesc.shader = shader.get();
  pipelineDesc.topology = PhGpuPrimitiveTopology::TriangleList;

  PhGpuVertexBinding binding0;
  binding0.binding = 0;
  binding0.stride = sizeof(Vertex);
  binding0.inputRate = PhGpuVertexInputRate::Vertex;
  pipelineDesc.vertexBindings.push_back(binding0);

  PhGpuVertexAttribute posAttr;
  posAttr.location = 0;
  posAttr.binding = 0;
  posAttr.format = PhGpuVertexFormat::Float3;
  posAttr.offset = 0;
  pipelineDesc.vertexAttributes.push_back(posAttr);

  PhGpuVertexAttribute colorAttr;
  colorAttr.location = 1;
  colorAttr.binding = 0;
  colorAttr.format = PhGpuVertexFormat::Float4;
  colorAttr.offset = 12;
  pipelineDesc.vertexAttributes.push_back(colorAttr);

  pipelineDesc.colorAttachmentFormats.push_back(PhGpuTextureFormat::RGBA8);

  auto pipeline = gpuDevice->createGraphicsPipeline(pipelineDesc);
  if (!pipeline || !pipeline->isValid()) {
    return;
  }

  // Render
  auto commandBuffer = gpuDevice->acquireCommandBuffer();
  if (!commandBuffer || !commandBuffer->isValid()) {
    return;
  }

  PhGpuColorTargetInfo colorTarget;
  colorTarget.texture = m_renderTarget.get();
  colorTarget.clearColor = PhColor(0.1f, 0.1f, 0.2f, 1.0f);
  colorTarget.clear = true;
  colorTarget.store = true;

  if (!commandBuffer->beginRenderPass(&colorTarget, 1, nullptr)) {
    return;
  }

  commandBuffer->bindGraphicsPipeline(*pipeline);
  commandBuffer->bindVertexBuffer(0, *vertexBuffer, 0);
  commandBuffer->draw(3, 1, 0, 0);
  commandBuffer->endRenderPass();

  // Download texture to CPU
  if (!gpuDevice->downloadTexture(*commandBuffer, *m_renderTarget,
                                  m_cpuBuffer.data())) {
    return;
  }

  // Update QSGTexture
  if (m_qsgTexture) {
    delete m_qsgTexture;
    m_qsgTexture =
        m_window->createTextureFromImage(m_cpuImage, QQuickWindow::TextureIsOpaque);
    setTexture(m_qsgTexture);
  }
}

void SdlGpuRenderer::SdlGpuNode::createRenderTarget(int width, int height) {
  cleanupRenderTarget();

  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
  if (!gs || !gs->getDevice()) {
    return;
  }

  // Create render target texture
  PhGpuTextureDesc desc;
  desc.type = PhGpuTextureType::Texture2D;
  desc.format = PhGpuTextureFormat::RGBA8;
  desc.usage = PhGpuTextureUsage::ColorTarget;
  desc.width = width;
  desc.height = height;
  desc.depthOrLayers = 1;
  desc.mipLevels = 1;

  m_renderTarget = gs->getDevice()->createTexture(desc);

  if (!m_renderTarget || !m_renderTarget->isValid()) {
    return;
  }

  // Allocate CPU buffer
  size_t bufferSize = width * height * 4;
  m_cpuBuffer.resize(bufferSize);

  // Create QImage wrapper
  m_cpuImage = QImage(m_cpuBuffer.data(), width, height, width * 4,
                      QImage::Format_RGBA8888);

  // Create QSGTexture
  m_qsgTexture =
      m_window->createTextureFromImage(m_cpuImage, QQuickWindow::TextureIsOpaque);
  if (!m_qsgTexture) {
    m_renderTarget.reset();
    m_cpuBuffer.clear();
    m_cpuImage = QImage();
    return;
  }

  setTexture(m_qsgTexture);
  setTextureCoordinatesTransform(QSGSimpleTextureNode::NoTransform);
  setFiltering(QSGTexture::Linear);
}

void SdlGpuRenderer::SdlGpuNode::cleanupRenderTarget() {
  m_renderTarget.reset();

  if (m_qsgTexture) {
    delete m_qsgTexture;
    m_qsgTexture = nullptr;
  }

  m_cpuBuffer.clear();
  m_cpuImage = QImage();
}
