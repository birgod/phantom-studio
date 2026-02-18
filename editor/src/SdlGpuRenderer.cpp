#include "SdlGpuRenderer.hpp"
#include <PhCamera3d.hpp>
#include <PhEngine.hpp>
#include <PhGraphicsServer.hpp>
#include <PhMaterial3d.hpp>
#include <PhMeshRenderer3d.hpp>
#include <PhModel3d.hpp>
#include <PhNode3d.hpp>
#include <PhScene3d.hpp>
#include <PhScene3dRenderer.hpp>
#include <QQuickWindow>
#include <iostream>

// ============================================================================
// SdlGpuNode class definition (kept in .cpp to isolate GPU details)
// ============================================================================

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
  QQuickItem *m_item;
  QQuickWindow *m_window;
  QSize m_size;
  qreal m_dpr = 1.0;
  int m_viewId;

  // Offscreen scene renderer (owns render target + CPU pixel buffer)
  PhScene3dRenderer m_sceneRenderer;

  // Qt resources
  QImage m_cpuImage;
  QSGTexture *m_qsgTexture = nullptr;

  // 3D model rendering resources
  std::shared_ptr<PhModel3d> m_model;

  // Scene 3d (declare nodes before scene for correct RAII destruction order)
  std::unique_ptr<PhNode3d> m_cameraNode;
  std::unique_ptr<PhNode3d> m_modelNode;
  std::shared_ptr<PhMaterial3d> m_material;
  std::unique_ptr<PhScene3d>
      m_scene3d; // destroyed first (scene root has raw pointers to nodes)
};

// ============================================================================
// SdlGpuRenderer implementation
// ============================================================================

static bool hasGpuDevice() {
  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
  return gs && gs->getDevice();
}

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
  if (!hasGpuDevice() || !m_node) {
    return;
  }

  // Render to our offscreen texture
  window()->beginExternalCommands();
  m_node->render();
  window()->endExternalCommands();
}

QSGNode *SdlGpuRenderer::updatePaintNode(QSGNode *oldNode,
                                         UpdatePaintNodeData *) {
  if (!hasGpuDevice()) {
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

SdlGpuRenderer::SdlGpuNode::~SdlGpuNode() {
  if (m_qsgTexture) {
    delete m_qsgTexture;
    m_qsgTexture = nullptr;
  }
}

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

  // (Re)create the render target via PhScene3dRenderer
  m_sceneRenderer.setClearColor(PhColor(0.1f, 0.1f, 0.2f, 1.0f));
  m_sceneRenderer.setSize(m_size.width(), m_size.height());

  if (m_sceneRenderer.isReady()) {
    m_cpuImage =
        QImage(m_sceneRenderer.pixels(), m_size.width(), m_size.height(),
               m_size.width() * 4, QImage::Format_RGBA8888);

    if (m_qsgTexture) {
      delete m_qsgTexture;
    }
    m_qsgTexture = m_window->createTextureFromImage(
        m_cpuImage, QQuickWindow::TextureIsOpaque);
    setTexture(m_qsgTexture);
    setTextureCoordinatesTransform(QSGSimpleTextureNode::NoTransform);
    setFiltering(QSGTexture::Linear);
  }

  setRect(m_item->boundingRect());
}

void SdlGpuRenderer::SdlGpuNode::render() {
  if (!m_sceneRenderer.isReady()) {
    return;
  }

  // モデルの初期化（初回のみ）
  if (!m_model) {
    m_model = std::make_shared<PhModel3d>();
    if (!m_model->loadFromFile("Duck.glb")) {
      std::cerr << "Warning: Failed to load model Duck.glb, will not render."
                << std::endl;
      return;
    }

    if (!m_model->isGpuReady()) {
      std::cerr << "Warning: Model GPU resources not ready." << std::endl;
      return;
    }
  }

  // PhScene3d 初期化（初回のみ）
  if (!m_scene3d && m_model) {
    // マテリアル
    m_material = std::make_shared<PhMaterial3d>();
    if (!m_material->loadShader("../bin/shader/mesh.vert.spv",
                                "../bin/shader/mesh.frag.spv")) {
      std::cerr << "Error: Failed to load material shader." << std::endl;
      return;
    }

    // カメラノード
    m_cameraNode = std::make_unique<PhNode3d>("Camera");
    m_cameraNode->transform().setPosition(PhVector3f(0.0f, 0.0f, -5.0f));
    auto camera = std::make_shared<PhCamera3d>();
    float aspect = m_size.width() > 0 && m_size.height() > 0
                       ? float(m_size.width()) / float(m_size.height())
                       : 1.0f;
    camera->setPerspective(60.0f, aspect, 0.1f, 1000.0f);
    m_cameraNode->addComponent(camera);

    // モデルノード
    m_modelNode = std::make_unique<PhNode3d>("Duck");
    m_modelNode->transform().setScale(0.01f);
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

  // PhScene3dRenderer 経由でシーンをレンダリング
  if (m_scene3d && m_sceneRenderer.render(*m_scene3d)) {
    // 新しいピクセルデータで QSGTexture を更新
    if (m_qsgTexture) {
      delete m_qsgTexture;
    }
    m_qsgTexture = m_window->createTextureFromImage(
        m_cpuImage, QQuickWindow::TextureIsOpaque);
    setTexture(m_qsgTexture);
  }
}

#include "SdlGpuRenderer.moc"
