#include "SdlGpuRenderer.hpp"
#include <PhCamera3d.hpp>
#include <PhEngine.hpp>
#include <PhGpuCommandBuffer.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuPipeline.hpp>
#include <PhGpuShader.hpp>
#include <PhGpuTexture.hpp>
#include <PhGraphicsServer.hpp>
#include <PhMaterial3d.hpp>
#include <PhMesh3d.hpp>
#include <PhMeshRenderer3d.hpp>
#include <PhModel3d.hpp>
#include <PhNode3d.hpp>
#include <PhScene3d.hpp>
#include <PhTexture.hpp>
#include <QQuickWindow>
#include <iostream>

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

  // モデルの初期化（初回のみ）
  if (!m_model) {
    m_model = std::make_shared<PhModel3d>();
    if (!m_model->loadFromFile("Duck.glb")) {
      std::cerr << "Warning: Failed to load model Duck.glb, will not render." << std::endl;
      return;
    }
    // loadFromFile() automatically calls prepareGpuResources()

    if (!m_model->isGpuReady()) {
      std::cerr << "Warning: Model GPU resources not ready." << std::endl;
      return;
    }
  }

  // シェーダーとパイプライン作成（初回のみ）
  if (!m_shader) {
    m_shader = gpuDevice->newShader();
    if (!m_shader->loadVertexSpirvFromFile("../bin/shader/mesh.vert.spv") ||
        !m_shader->loadFragmentSpirvFromFile("../bin/shader/mesh.frag.spv")) {
      std::cerr << "Error: Failed to load mesh shaders." << std::endl;
      return;
    }

    if (!m_shader->create() || !m_shader->isValid()) {
      std::cerr << "Error: Failed to create mesh shader." << std::endl;
      return;
    }
  }

  if (!m_pipeline) {
    m_pipeline = std::shared_ptr<PhGpuPipeline>(gpuDevice->newPipeline());

    PhGpuGraphicsPipelineDesc pipelineDesc;
    pipelineDesc.shader = m_shader.get();
    pipelineDesc.topology = PhGpuPrimitiveTopology::TriangleList;

    // 頂点バインディング
    PhGpuVertexBinding binding0;
    binding0.binding = 0;
    binding0.stride = sizeof(PhMesh3d::Vertex); // position[3] + normal[3] + color[4] + texCoord[2] = 48 bytes
    binding0.inputRate = PhGpuVertexInputRate::Vertex;
    pipelineDesc.vertexBindings.push_back(binding0);

    // position属性
    PhGpuVertexAttribute posAttr;
    posAttr.location = 0;
    posAttr.binding = 0;
    posAttr.format = PhGpuVertexFormat::Float3;
    posAttr.offset = 0;
    pipelineDesc.vertexAttributes.push_back(posAttr);

    // normal属性
    PhGpuVertexAttribute normalAttr;
    normalAttr.location = 1;
    normalAttr.binding = 0;
    normalAttr.format = PhGpuVertexFormat::Float3;
    normalAttr.offset = 12;
    pipelineDesc.vertexAttributes.push_back(normalAttr);

    // color属性
    PhGpuVertexAttribute colorAttr;
    colorAttr.location = 2;
    colorAttr.binding = 0;
    colorAttr.format = PhGpuVertexFormat::Float4;
    colorAttr.offset = 24;
    pipelineDesc.vertexAttributes.push_back(colorAttr);

    // texCoord属性
    PhGpuVertexAttribute texCoordAttr;
    texCoordAttr.location = 3;
    texCoordAttr.binding = 0;
    texCoordAttr.format = PhGpuVertexFormat::Float2;
    texCoordAttr.offset = 40;
    pipelineDesc.vertexAttributes.push_back(texCoordAttr);

    pipelineDesc.colorAttachmentFormats.push_back(PhGpuTextureFormat::RGBA8);

    m_pipeline->setDescriptor(pipelineDesc);

    if (!m_pipeline->create()) {
      std::cerr << "Error: Failed to create mesh pipeline." << std::endl;
      return;
    }
  }

  // PhScene3d 初期化（初回のみ）
  if (!m_scene3d && m_model && m_pipeline) {
    // マテリアル（既存のパイプラインをラップ）
    m_material = std::make_shared<PhMaterial3d>();
    m_material->setShader(m_pipeline);

    // カメラノード
    m_cameraNode = std::make_unique<PhNode3d>("Camera");
    auto camera = std::make_shared<PhCamera3d>();
    float aspect = m_size.width() > 0 && m_size.height() > 0
                       ? float(m_size.width()) / float(m_size.height())
                       : 1.0f;
    camera->setPerspective(60.0f, aspect, 0.1f, 1000.0f);
    m_cameraNode->addComponent(camera);

    // モデルノード
    m_modelNode = std::make_unique<PhNode3d>("Duck");
    auto meshRenderer = std::make_shared<PhMeshRenderer3d>();
    meshRenderer->setModel(m_model);
    meshRenderer->setMaterial(m_material);
    m_modelNode->addComponent(meshRenderer);

    // シーン構築
    m_scene3d = std::make_unique<PhScene3d>();
    m_scene3d->getRootNode()->addChild(m_cameraNode.get());
    m_scene3d->getRootNode()->addChild(m_modelNode.get());
    m_scene3d->setActiveCamera(camera.get());
    m_scene3d->start();
  }

  // コマンドバッファ取得
  auto commandBuffer = gpuDevice->acquireCommandBuffer();
  if (!commandBuffer || !commandBuffer->isValid()) {
    return;
  }

  // レンダーパス開始
  PhGpuColorTargetInfo colorTarget;
  colorTarget.texture = m_renderTarget.get();
  colorTarget.clearColor = PhColor(0.1f, 0.1f, 0.2f, 1.0f);
  colorTarget.clear = true;
  colorTarget.store = true;

  if (!commandBuffer->beginRenderPass(&colorTarget, 1, nullptr)) {
    return;
  }

  // PhScene3d 経由でシーングラフを描画
  if (m_scene3d) {
    m_scene3d->renderScene(*commandBuffer);
  }

  commandBuffer->endRenderPass();

  // Download texture to CPU
  if (!m_renderTarget->download(*commandBuffer, m_cpuBuffer.data())) {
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
  m_renderTarget = gs->getDevice()->newTexture();
  if (!m_renderTarget) {
    return;
  }

  m_renderTarget->setType(PhGpuTextureType::Texture2D);
  m_renderTarget->setFormat(PhGpuTextureFormat::RGBA8);
  m_renderTarget->setUsage(PhGpuTextureUsage::ColorTarget);
  m_renderTarget->setSize(width, height);
  m_renderTarget->setMipLevels(1);

  if (!m_renderTarget->create()) {
    m_renderTarget.reset();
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
