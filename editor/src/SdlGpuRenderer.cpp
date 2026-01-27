#include "SdlGpuRenderer.hpp"
#include <PhByteArray.hpp>
#include <PhColor.hpp>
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
#include <QSGRendererInterface>
#include <SDL3/SDL_gpu.h>
#include <rhi/qrhi.h>

namespace {
// Helper function to load shader file
PhByteArray loadShaderFile(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    qWarning() << "Failed to open shader file:" << path;
    return PhByteArray();
  }

  QByteArray data = file.readAll();
  return PhByteArray(reinterpret_cast<const uint8_t *>(data.data()),
                     data.size());
}
} // namespace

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

bool SdlGpuRenderer::initializeGraphics() {
  auto &engine = PhEngine::getInstance();
  if (engine.isInitialized()) {
    return true;
  }

  // PhEngine initialization is handled externally.
  // We just verify that it is initialized and we can access the device.
  if (!engine.isInitialized()) {
    qWarning() << "PhEngine is not initialized! SdlGpuRenderer requires "
                  "PhEngine to be initialized externally.";
    return false;
  }

  auto *gs = engine.getServer<PhGraphicsServer>();
  if (!gs) {
    qWarning() << "PhGraphicsServer not found in PhEngine";
    return false;
  }

  auto *device = gs->getDevice();
  if (!device) {
    qWarning() << "PhGpuDevice not found in PhGraphicsServer";
    return false;
  }

  // Debug output only if we haven't logged it before or it's useful?
  // Just keeping it simple.
  return true;
}

void SdlGpuRenderer::shutdownGraphics() {
  // PhEngine finalization is handled externally.
}

PhGpuDevice *SdlGpuRenderer::device() {
  if (auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>()) {
    return gs->getDevice();
  }
  return nullptr;
}

void SdlGpuRenderer::handleWindowChanged(QQuickWindow *window) {
  qDebug() << "SdlGpuRenderer::handleWindowChanged" << window;
  if (!window) {
    return;
  }

  // Check if engine is initialized, warn if not.
  if (!PhEngine::getInstance().isInitialized()) {
    qWarning() << "SdlGpuRenderer: PhEngine not initialized when window "
                  "changed. Rendering may fail.";
  } else {
    qDebug() << "PhEngine is initialized";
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
  if (!PhEngine::getInstance().isInitialized() || !m_node) {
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
  if (!PhEngine::getInstance().isInitialized()) {
    qDebug() << "Engine not initialized, returning oldNode";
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

  if (!m_colorTexture || m_cpuBuffer.isEmpty() || !SdlGpuRenderer::device()) {
    qDebug() << "Missing resources, skipping render";
    return;
  }

  auto *device = SdlGpuRenderer::device();

  // Step 1: Render triangle to SDL_GPU texture
  qDebug() << "Rendering triangle to SDL_GPU texture";
  auto cmdBuffer = device->acquireCommandBuffer();
  if (!cmdBuffer) {
    qWarning() << "Failed to acquire command buffer";
    return;
  }

  PhGpuColorTargetInfo colorTarget;
  colorTarget.texture = m_colorTexture.get();
  colorTarget.clearColor =
      PhColor(0.1f, 0.1f, 0.1f, 1.0f); // Dark gray background
  colorTarget.clear = true;
  colorTarget.store = true;

  if (!cmdBuffer->beginRenderPass(&colorTarget, 1, nullptr)) {
    qWarning() << "Failed to begin SDL_GPU render pass";
    return;
  }

  // Draw triangle if resources are ready
  if (m_pipeline && m_vertexBuffer) {
    qDebug() << "Binding graphics pipeline";
    cmdBuffer->bindGraphicsPipeline(*m_pipeline);

    qDebug() << "Binding vertex buffer";
    cmdBuffer->bindVertexBuffer(0, *m_vertexBuffer);

    qDebug() << "Issuing draw command for 3 vertices";
    cmdBuffer->draw(3); // 3 vertices for triangle
    qDebug() << "Triangle draw command issued";
  } else {
    qWarning() << "Pipeline or vertex buffer not ready";
    qWarning() << "  Pipeline valid:" << (m_pipeline != nullptr);
    qWarning() << "  Vertex buffer valid:" << (m_vertexBuffer != nullptr);
  }

  cmdBuffer->endRenderPass();

  // Submit render commands first
  device->submit(*cmdBuffer);
  qDebug() << "SDL_GPU rendering complete";

  // Step 2: Download texture from GPU to CPU (creates internal copy pass and submits)
  qDebug() << "Downloading texture from GPU to CPU";
  auto downloadCmd = device->acquireCommandBuffer();
  if (!downloadCmd) {
    qWarning() << "Failed to acquire command buffer for download";
    return;
  }

  // downloadTexture will submit the command buffer internally
  if (!device->downloadTexture(*downloadCmd, *m_colorTexture, m_cpuBuffer.data())) {
    qWarning() << "Failed to download texture from GPU";
    return;
  }
  qDebug() << "Texture downloaded successfully:" << m_size.width() << "x" << m_size.height();

  // Step 3: Update QSGTexture from QImage
  // QImage already wraps m_cpuBuffer, so it's automatically updated
  // We need to tell Qt to recreate the texture from the updated image
  if (m_qsgTexture) {
    delete m_qsgTexture;
    m_qsgTexture = m_window->createTextureFromImage(
        m_cpuImage, QQuickWindow::TextureIsOpaque);
    setTexture(m_qsgTexture);
    qDebug() << "QSGTexture updated from CPU buffer";
  }

  qDebug() << "Render complete - should show cyan if CPU transfer works";
}

void SdlGpuRenderer::SdlGpuNode::createRenderTarget(int width, int height) {
  qDebug() << "createRenderTarget:" << width << "x" << height;
  cleanupRenderTarget();

  auto *device = SdlGpuRenderer::device();
  if (!device) {
    qWarning() << "Device is null";
    return;
  }

  auto rhi = m_window->rhi();
  if (!rhi) {
    qWarning() << "RHI not available";
    return;
  }

  QSGRendererInterface *rif = m_window->rendererInterface();
  qDebug() << "Graphics API:" << rif->graphicsApi();

  // Determine native texture type
  PhGpuNativeTextureType nativeType = PhGpuNativeTextureType::Vulkan;
  switch (rif->graphicsApi()) {
  case QSGRendererInterface::VulkanRhi:
    nativeType = PhGpuNativeTextureType::Vulkan;
    qDebug() << "Using Vulkan";
    break;
  case QSGRendererInterface::Direct3D11Rhi:
    nativeType = PhGpuNativeTextureType::D3D12;
    qDebug() << "Using D3D12";
    break;
  case QSGRendererInterface::MetalRhi:
    nativeType = PhGpuNativeTextureType::Metal;
    qDebug() << "Using Metal";
    break;
  default:
    qWarning() << "Unsupported RHI backend";
    return;
  }

  // CPU TRANSFER APPROACH: SDL_GPU renders to texture, then copy to QImage
  qDebug() << "Creating SDL_GPU offscreen texture (CPU transfer approach)";

  // Step 1: Create SDL_GPU texture for rendering
  PhGpuTextureDesc colorDesc;
  colorDesc.type = PhGpuTextureType::Texture2D;
  colorDesc.format = PhGpuTextureFormat::RGBA8;
  colorDesc.usage = PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler;
  colorDesc.width = width;
  colorDesc.height = height;
  colorDesc.depthOrLayers = 1;
  colorDesc.mipLevels = 1;
  colorDesc.sampleCount = 1;

  m_colorTexture = device->createTexture(colorDesc);
  if (!m_colorTexture) {
    qWarning() << "Failed to create SDL_GPU texture";
    return;
  }
  qDebug() << "SDL_GPU texture created successfully";

  // Step 2: Allocate CPU buffer for texture download
  // RGBA8 = 4 bytes per pixel
  size_t bufferSize = width * height * 4;
  m_cpuBuffer.resize(bufferSize);
  qDebug() << "CPU buffer allocated:" << bufferSize << "bytes";

  // Step 3: Create initial QImage that will be updated each frame
  // Note: QImage does NOT take ownership of data, so m_cpuBuffer must stay
  // alive
  m_cpuImage = QImage(reinterpret_cast<uchar *>(m_cpuBuffer.data()), width,
                      height, width * 4, QImage::Format_RGBA8888);
  qDebug() << "QImage created:" << m_cpuImage.size();

  // Step 4: Create initial QSGTexture from QImage
  m_qsgTexture = m_window->createTextureFromImage(
      m_cpuImage, QQuickWindow::TextureIsOpaque);
  if (!m_qsgTexture) {
    qWarning() << "Failed to create QSGTexture from QImage";
    m_colorTexture.reset();
    m_cpuBuffer.clear();
    m_cpuImage = QImage();
    return;
  }
  qDebug() << "QSGTexture created from QImage";

  setTexture(m_qsgTexture);
  setTextureCoordinatesTransform(QSGSimpleTextureNode::NoTransform);
  setFiltering(QSGTexture::Linear);

  // Initialize triangle rendering resources
  initializeTriangle();

  qDebug() << "Render target created (CPU transfer mode):" << width << "x"
           << height;
}

void SdlGpuRenderer::SdlGpuNode::initializeTriangle() {
  qDebug() << "Initializing triangle rendering resources";
  auto *device = SdlGpuRenderer::device();
  if (!device) {
    qWarning() << "Device is null";
    return;
  }

  // Vertex data: position (vec3) + color (vec4)
  struct Vertex {
    float position[3];
    float color[4];
  };

  // Use EXACT same coordinates as SDL GPU sample code
  Vertex vertices[] = {
      {{ 0.0f,  0.5f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},  // Top (red)
      {{ 0.5f, -0.5f, 0.0f}, {0.0f, 1.0f, 0.0f, 1.0f}},  // Right-bottom (green)
      {{-0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f, 1.0f}}   // Left-bottom (blue)
  };

  PhByteArray vertexData(reinterpret_cast<const uint8_t *>(vertices),
                         sizeof(vertices));

  qDebug() << "Vertex data size:" << vertexData.size() << "bytes";
  qDebug() << "Expected size:" << sizeof(vertices) << "bytes (3 vertices * " << sizeof(Vertex) << " bytes)";
  qDebug() << "Vertex 0:" << vertices[0].position[0] << vertices[0].position[1] << vertices[0].position[2];
  qDebug() << "Vertex 1:" << vertices[1].position[0] << vertices[1].position[1] << vertices[1].position[2];
  qDebug() << "Vertex 2:" << vertices[2].position[0] << vertices[2].position[1] << vertices[2].position[2];

  // Create vertex buffer
  PhGpuBufferDesc bufferDesc;
  bufferDesc.type = PhGpuBufferType::Vertex;
  bufferDesc.usage = PhGpuBufferUsage::Static;
  bufferDesc.size = vertexData.size();

  m_vertexBuffer = device->createBuffer(bufferDesc, vertexData);
  if (!m_vertexBuffer) {
    qWarning() << "Failed to create vertex buffer";
    return;
  }
  qDebug() << "Vertex buffer created successfully";

  // Load shaders - try multiple paths
  auto findShaderPath = [](const QString &filename) -> QString {
    QStringList searchPaths = {
        filename,                       // Direct path
        "bin/shader/" + filename,       // Relative from exe
        "../bin/shader/" + filename,    // One level up
        "../../bin/shader/" + filename, // Two levels up
        QCoreApplication::applicationDirPath() + "/shader/" + filename,
        QCoreApplication::applicationDirPath() + "/../shader/" + filename};

    for (const QString &path : searchPaths) {
      if (QFile::exists(path)) {
        qDebug() << "Found shader at:" << path;
        return path;
      }
    }
    qWarning() << "Shader not found:" << filename;
    return QString();
  };

  QString vertPath = findShaderPath("basic.vert.spv");
  QString fragPath = findShaderPath("basic.frag.spv");

  if (vertPath.isEmpty() || fragPath.isEmpty()) {
    qWarning() << "Failed to find shader files";
    qWarning() << "Current directory:" << QDir::currentPath();
    qWarning() << "Application directory:"
               << QCoreApplication::applicationDirPath();
    return;
  }

  PhByteArray vertShader = loadShaderFile(vertPath);
  PhByteArray fragShader = loadShaderFile(fragPath);

  if (vertShader.empty() || fragShader.empty()) {
    qWarning() << "Failed to load shaders";
    return;
  }

  m_shader = device->createShaderFromSpirv(vertShader, fragShader);
  if (!m_shader) {
    qWarning() << "Failed to create shader";
    return;
  }
  qDebug() << "Shader created";

  // Create pipeline
  PhGpuGraphicsPipelineDesc pipelineDesc;
  pipelineDesc.shader = m_shader.get();

  pipelineDesc.vertexAttributes = {
      {0, 0, PhGpuVertexFormat::Float3, 0},                // position
      {1, 0, PhGpuVertexFormat::Float4, sizeof(float) * 3} // color
  };

  pipelineDesc.vertexBindings = {
      {0, sizeof(Vertex), PhGpuVertexInputRate::Vertex}};

  pipelineDesc.depthTestEnable = false;
  pipelineDesc.depthWriteEnable =
      false; // Disable depth write as we have no depth buffer
  pipelineDesc.cullMode = false; // Disable culling (SDL_GPU_CULLMODE_NONE)

  pipelineDesc.topology = PhGpuPrimitiveTopology::TriangleList;
  pipelineDesc.colorAttachmentCount = 1;
  pipelineDesc.colorAttachmentFormats = {
      static_cast<uint32_t>(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM)};

  qDebug() << "Pipeline config: Depth Test=" << pipelineDesc.depthTestEnable
           << "Depth Write=" << pipelineDesc.depthWriteEnable;

  m_pipeline = device->createGraphicsPipeline(pipelineDesc);
  if (!m_pipeline) {
    qWarning() << "Failed to create graphics pipeline";
    return;
  }
  qDebug() << "Graphics pipeline created";
}

void SdlGpuRenderer::SdlGpuNode::cleanupRenderTarget() {
  qDebug() << "cleanupRenderTarget start";

  // Clean up SDL_GPU textures
  m_colorTexture.reset();
  m_vertexBuffer.reset();
  m_shader.reset();
  m_pipeline.reset();

  // Clean up Qt resources
  if (m_qsgTexture) {
    qDebug() << "Deleting QSGTexture";
    delete m_qsgTexture;
    m_qsgTexture = nullptr;
  }

  // Clean up CPU resources
  m_cpuBuffer.clear();
  m_cpuImage = QImage();

  // NOTE: Don't call setTexture(nullptr) - it causes crashes
  qDebug() << "cleanupRenderTarget complete";
}
