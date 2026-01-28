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
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QQuickWindow>

SdlGpuRenderer::SdlGpuRenderer(QQuickItem *parent) : QQuickItem(parent) {
  qDebug() << "SdlGpuRenderer constructor";
  setFlag(QQuickItem::ItemHasContents, true);
  connect(this, &QQuickItem::windowChanged, this,
          &SdlGpuRenderer::handleWindowChanged);
  qDebug() << "SdlGpuRenderer constructor complete";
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
  qDebug() << "SdlGpuRenderer::handleWindowChanged" << window;
  if (!window) {
    return;
  }

  connect(window, &QQuickWindow::beforeSynchronizing, this,
          &SdlGpuRenderer::handleBeforeSynchronizing, Qt::DirectConnection);
  connect(window, &QQuickWindow::beforeRendering, this,
          &SdlGpuRenderer::handleBeforeRendering, Qt::DirectConnection);
  connect(window, &QQuickWindow::sceneGraphInvalidated, this,
          &SdlGpuRenderer::invalidateSceneGraph, Qt::DirectConnection);
  qDebug() << "Window connections established";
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
  qDebug() << "SdlGpuRenderer::updatePaintNode";
  if (!gpuDevice()) {
    qDebug() << "Device not initialized, returning oldNode";
    return oldNode;
  }

  SdlGpuNode *node = static_cast<SdlGpuNode *>(oldNode);
  const QSize size = boundingRect().size().toSize();

  qDebug() << "Paint node size:" << size;

  if (size.width() <= 0 || size.height() <= 0) {
    qDebug() << "Invalid size, deleting node";
    delete node;
    m_node = nullptr;
    return nullptr;
  }

  if (!node) {
    qDebug() << "Creating new SdlGpuNode";
    node = new SdlGpuNode(m_viewId, this);
    m_node = node;
    qDebug() << "SdlGpuNode created";
  }

  qDebug() << "Calling node->sync()";
  node->sync();
  qDebug() << "node->sync() complete";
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
  qDebug() << "SdlGpuNode constructor, viewId:" << viewId;
  m_window = item->window();
  qDebug() << "SdlGpuNode constructor complete, window:" << m_window;
}

SdlGpuRenderer::SdlGpuNode::~SdlGpuNode() { cleanupRenderTarget(); }

QSGTexture *SdlGpuRenderer::SdlGpuNode::texture() const {
  return QSGSimpleTextureNode::texture();
}

void SdlGpuRenderer::SdlGpuNode::sync() {
  qDebug() << "SdlGpuNode::sync() start";
  m_dpr = m_window->effectiveDevicePixelRatio();
  const QSize newSize =
      (QSizeF(m_item->width(), m_item->height()) * m_dpr).toSize();

  qDebug() << "New size:" << newSize << "Old size:" << m_size;

  if (newSize == m_size && m_qsgTexture) {
    qDebug() << "Size unchanged and textures exist, skipping";
    return;
  }

  m_size = newSize;
  qDebug() << "Creating render target:" << m_size.width() << "x"
           << m_size.height();
  createRenderTarget(m_size.width(), m_size.height());
  qDebug() << "Setting rect";
  setRect(m_item->boundingRect());
  qDebug() << "SdlGpuNode::sync() complete";
}

void SdlGpuRenderer::SdlGpuNode::render() {
  qDebug() << "SdlGpuNode::render() start";

  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
  if (!gs || !gs->getDevice() || !m_renderTarget || !m_renderTarget->isValid() ||
      m_cpuBuffer.empty()) {
    qDebug() << "Missing resources, skipping render";
    return;
  }

  auto *gpuDevice = gs->getDevice();

  // === EXACT COPY OF SAMPLE CODE ===
  typedef struct {
    float position[3];
    float color[4];
  } Vertex;

  static const Vertex triangle_vertices[] = {
      {{0.0f, 0.5f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
      {{0.5f, -0.5f, 0.0f}, {0.0f, 1.0f, 0.0f, 1.0f}},
      {{-0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f, 1.0f}},
  };

  // Load shaders using PhGpuShader
  auto shader = gpuDevice->createShaderFromSpirvFiles(
      "../bin/shader/basic.vert.spv", "../bin/shader/basic.frag.spv");
  if (!shader || !shader->isValid()) {
    qWarning() << "Failed to create shader";
    return;
  }

  // Vertex buffer using PhGpuBuffer
  PhGpuBufferDesc bufferDesc;
  bufferDesc.type = PhGpuBufferType::Vertex;
  bufferDesc.usage = PhGpuBufferUsage::Static;
  bufferDesc.size = sizeof(triangle_vertices);

  PhByteArray vertexData(reinterpret_cast<const uint8_t *>(triangle_vertices),
                         sizeof(triangle_vertices));
  auto vertexBuffer = gpuDevice->createBuffer(bufferDesc, vertexData);

  if (!vertexBuffer || !vertexBuffer->isValid()) {
    qWarning() << "Failed to create vertex buffer";
    return;
  }

  // Pipeline using PhGpuPipeline
  PhGpuGraphicsPipelineDesc pipelineDesc;
  pipelineDesc.shader = shader.get();
  pipelineDesc.topology = PhGpuPrimitiveTopology::TriangleList;

  // Vertex bindings
  PhGpuVertexBinding binding0;
  binding0.binding = 0;
  binding0.stride = sizeof(Vertex);
  binding0.inputRate = PhGpuVertexInputRate::Vertex;
  pipelineDesc.vertexBindings.push_back(binding0);

  // Vertex attributes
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

  // Color attachment format
  pipelineDesc.colorAttachmentFormats.push_back(PhGpuTextureFormat::RGBA8);

  auto pipeline = gpuDevice->createGraphicsPipeline(pipelineDesc);
  if (!pipeline || !pipeline->isValid()) {
    qWarning() << "Failed to create pipeline";
    return;
  }

  // Render using PhGpuCommandBuffer
  auto commandBuffer = gpuDevice->acquireCommandBuffer();
  if (!commandBuffer || !commandBuffer->isValid()) {
    qWarning() << "Failed to acquire command buffer";
    return;
  }

  // Begin render pass
  PhGpuColorTargetInfo colorTarget;
  colorTarget.texture = m_renderTarget.get();
  colorTarget.clearColor = PhColor(0.1f, 0.1f, 0.2f, 1.0f);
  colorTarget.clear = true;
  colorTarget.store = true;

  if (!commandBuffer->beginRenderPass(&colorTarget, 1, nullptr)) {
    qWarning() << "Failed to begin render pass";
    return;
  }

  commandBuffer->bindGraphicsPipeline(*pipeline);
  commandBuffer->bindVertexBuffer(0, *vertexBuffer, 0);
  commandBuffer->draw(3, 1, 0, 0);
  commandBuffer->endRenderPass();

  // Download texture to CPU using PhGpuDevice::downloadTexture
  if (!gpuDevice->downloadTexture(*commandBuffer, *m_renderTarget,
                                  m_cpuBuffer.data())) {
    qWarning() << "Failed to download texture";
    return;
  }

  // Debug: Check center pixel
  int centerX = m_size.width() / 2;
  int centerY = m_size.height() / 2;
  int pixelOffset = (centerY * m_size.width() + centerX) * 4;
  if (pixelOffset + 3 < static_cast<int>(m_cpuBuffer.size())) {
    uint8_t r = m_cpuBuffer[pixelOffset];
    uint8_t g = m_cpuBuffer[pixelOffset + 1];
    uint8_t b = m_cpuBuffer[pixelOffset + 2];
    uint8_t a = m_cpuBuffer[pixelOffset + 3];
    qDebug() << "Center pixel RGBA:" << r << g << b << a;
  }

  // Resources are automatically released when unique_ptr goes out of scope

  // Update QSGTexture
  if (m_qsgTexture) {
    delete m_qsgTexture;
    m_qsgTexture =
        m_window->createTextureFromImage(m_cpuImage, QQuickWindow::TextureIsOpaque);
    setTexture(m_qsgTexture);
  }

  qDebug() << "SDL_GPU rendering complete";
}

void SdlGpuRenderer::SdlGpuNode::createRenderTarget(int width, int height) {
  qDebug() << "createRenderTarget:" << width << "x" << height;
  cleanupRenderTarget();

  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
  if (!gs || !gs->getDevice()) {
    qWarning() << "Device is null";
    return;
  }

  // Create render target texture using PhGpuTexture
  PhGpuTextureDesc desc;
  desc.type = PhGpuTextureType::Texture2D;
  desc.format = PhGpuTextureFormat::RGBA8;
  desc.usage = PhGpuTextureUsage::ColorTarget;
  desc.width = width;
  desc.height = height;
  desc.depthOrLayers = 1;
  desc.mipLevels = 1;
  // sampleCount defaults to PhGpuSampleCount::Count1 (no MSAA)

  m_renderTarget = gs->getDevice()->createTexture(desc);

  if (!m_renderTarget || !m_renderTarget->isValid()) {
    qWarning() << "Failed to create render target";
    return;
  }
  qDebug() << "Render target created (PhGpuTexture)";

  // Allocate CPU buffer
  size_t bufferSize = width * height * 4;
  m_cpuBuffer.resize(bufferSize);
  qDebug() << "CPU buffer allocated:" << bufferSize << "bytes";

  // Create QImage wrapper
  m_cpuImage = QImage(m_cpuBuffer.data(), width, height, width * 4,
                      QImage::Format_RGBA8888);
  qDebug() << "QImage created:" << m_cpuImage.size();

  // Create QSGTexture
  m_qsgTexture =
      m_window->createTextureFromImage(m_cpuImage, QQuickWindow::TextureIsOpaque);
  if (!m_qsgTexture) {
    qWarning() << "Failed to create QSGTexture";
    m_renderTarget.reset();
    m_cpuBuffer.clear();
    m_cpuImage = QImage();
    return;
  }
  qDebug() << "QSGTexture created";

  setTexture(m_qsgTexture);
  setTextureCoordinatesTransform(QSGSimpleTextureNode::NoTransform);
  setFiltering(QSGTexture::Linear);

  qDebug() << "Render target setup complete:" << width << "x" << height;
}

void SdlGpuRenderer::SdlGpuNode::cleanupRenderTarget() {
  qDebug() << "cleanupRenderTarget start";

  // PhGpuTexture handles cleanup internally via destroy()
  m_renderTarget.reset();

  if (m_qsgTexture) {
    delete m_qsgTexture;
    m_qsgTexture = nullptr;
  }

  m_cpuBuffer.clear();
  m_cpuImage = QImage();

  qDebug() << "cleanupRenderTarget complete";
}
