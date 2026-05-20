#include "PhScene3dView.hpp"
#include "PhEditorCameraController.hpp"
#include <PhEngine.hpp>
#include <PhGraphicsServer.hpp>
#include <PhImage.hpp>
#include <PhScene3d.hpp>
#include <PhScene3dRenderer.hpp>
#include <QCoreApplication>
#include <QMouseEvent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QWheelEvent>

// ============================================================================
// PhScene3dViewNode class definition (kept in .cpp to isolate GPU details)
// ============================================================================

class PhScene3dView::PhScene3dViewNode : public QSGTextureProvider,
                                   public QSGSimpleTextureNode {
  Q_OBJECT

public:
  PhScene3dViewNode(QQuickItem *item);
  ~PhScene3dViewNode() override;

  QSGTexture *texture() const override;
  void setScene(PhScene3d *scene);
  void sync();
  void render();

private:
  QQuickItem *m_item;
  QQuickWindow *m_window;
  qreal m_dpr = 1.0;

  // Offscreen scene renderer (owns render target + CPU image)
  PhScene3dRenderer m_sceneRenderer;

  // Qt resources
  QSGTexture *m_qsgTexture = nullptr;

  // Non-owning pointer to the scene set from outside
  PhScene3d *m_scene3d = nullptr;
};

// ============================================================================
// PhScene3dView implementation
// ============================================================================

static bool hasGpuDevice() {
  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
  return gs && gs->getDevice();
}

PhScene3dView::PhScene3dView(QQuickItem *parent) : QQuickItem(parent) {
  setFlag(QQuickItem::ItemHasContents, true);
  setAcceptedMouseButtons(Qt::AllButtons);
  setAcceptHoverEvents(false);
  m_cameraController = new PhEditorCameraController(this);
  connect(this, &QQuickItem::windowChanged, this,
          &PhScene3dView::handleWindowChanged);
}

PhScene3dView::~PhScene3dView() { releaseResources(); }

void PhScene3dView::setScene(PhScene3d *scene) {
  m_scene = scene;
  update();
}

void PhScene3dView::setCameraNode(PhNode3d *node) {
  m_cameraController->setCameraNode(node);
}

void PhScene3dView::setTargetPosition(const PhVector3f &pos) {
  m_cameraController->setTargetPosition(pos);
}

void PhScene3dView::handleWindowChanged(QQuickWindow *window) {
  if (!window) {
    return;
  }

  connect(window, &QQuickWindow::beforeSynchronizing, this,
          &PhScene3dView::handleBeforeSynchronizing, Qt::DirectConnection);
  connect(window, &QQuickWindow::beforeRendering, this,
          &PhScene3dView::handleBeforeRendering, Qt::DirectConnection);
  connect(window, &QQuickWindow::sceneGraphInvalidated, this,
          &PhScene3dView::invalidateSceneGraph, Qt::DirectConnection);
}

void PhScene3dView::handleBeforeSynchronizing() {
  // Called on render thread before scene graph sync
}

void PhScene3dView::handleBeforeRendering() {
  if (!hasGpuDevice() || !m_node) {
    return;
  }

  // Render to our offscreen texture
  window()->beginExternalCommands();
  m_node->render();
  window()->endExternalCommands();

  // Request next frame to keep continuous rendering
  update();
  window()->update();
}

QSGNode *PhScene3dView::updatePaintNode(QSGNode *oldNode,
                                         UpdatePaintNodeData *) {
  if (!hasGpuDevice()) {
    return oldNode;
  }

  PhScene3dViewNode *node = static_cast<PhScene3dViewNode *>(oldNode);
  const QSize size = boundingRect().size().toSize();

  if (size.width() <= 0 || size.height() <= 0) {
    delete node;
    m_node = nullptr;
    return nullptr;
  }

  if (!node) {
    node = new PhScene3dViewNode(this);
    m_node = node;
  }

  // Flush deferred node deletions before render thread resumes (safe sync point)
  if (m_scene)
    m_scene->flushPendingDeletions();

  // Pass the externally set scene to the node (called with main thread blocked)
  node->setScene(m_scene);
  node->sync();
  return node;
}

void PhScene3dView::geometryChange(const QRectF &newGeometry,
                                    const QRectF &oldGeometry) {
  QQuickItem::geometryChange(newGeometry, oldGeometry);
  if (newGeometry.size() != oldGeometry.size()) {
    m_cameraController->resize(int(newGeometry.width()),
                                int(newGeometry.height()));
    update();
  }
}

void PhScene3dView::mousePressEvent(QMouseEvent *e) {
  m_cameraController->mousePressEvent(e);
  if (m_cameraController->isDragging()) {
    grabMouse();
    setKeepMouseGrab(true);
    e->accept();
    update();
  }
}

void PhScene3dView::mouseMoveEvent(QMouseEvent *e) {
  m_cameraController->mouseMoveEvent(e);
  if (m_cameraController->isDragging()) {
    e->accept();
    update();
  }
}

void PhScene3dView::mouseReleaseEvent(QMouseEvent *e) {
  m_cameraController->mouseReleaseEvent(e);
  if (!m_cameraController->isDragging()) {
    setKeepMouseGrab(false);
    ungrabMouse();
  }
  if (e->isAccepted())
    update();
}

void PhScene3dView::wheelEvent(QWheelEvent *e) {
  m_cameraController->wheelEvent(e);
  if (e->isAccepted())
    update();
}

void PhScene3dView::invalidateSceneGraph() {
  m_node = nullptr; // Node is deleted by scene graph
}

void PhScene3dView::releaseResources() {
  // Node is owned by scene graph, don't delete here
  m_node = nullptr;
}

// ============================================================================
// PhScene3dViewNode implementation
// ============================================================================

PhScene3dView::PhScene3dViewNode::PhScene3dViewNode(QQuickItem *item)
    : m_item(item) {
  m_window = item->window();
}

PhScene3dView::PhScene3dViewNode::~PhScene3dViewNode() {
  if (m_qsgTexture) {
    delete m_qsgTexture;
    m_qsgTexture = nullptr;
  }
}

QSGTexture *PhScene3dView::PhScene3dViewNode::texture() const {
  return QSGSimpleTextureNode::texture();
}

void PhScene3dView::PhScene3dViewNode::setScene(PhScene3d *scene) {
  m_scene3d = scene;
}

void PhScene3dView::PhScene3dViewNode::sync() {
  m_dpr = m_window->effectiveDevicePixelRatio();
  const QSize newSize =
      (QSizeF(m_item->width(), m_item->height()) * m_dpr).toSize();

  m_sceneRenderer.setClearColor(PhColor(0.1f, 0.1f, 0.2f, 1.0f));
  m_sceneRenderer.setSize(newSize.width(), newSize.height());

  // Upload latest rendered image to QSG texture every frame
  const PhImage *img = m_sceneRenderer.image();
  if (img && img->isValid()) {
    QImage qimg(img->data(), img->width(), img->height(),
                img->width() * 4, QImage::Format_RGBA8888);
    delete m_qsgTexture;
    m_qsgTexture = m_window->createTextureFromImage(qimg,
                                                    QQuickWindow::TextureIsOpaque);
    setTexture(m_qsgTexture);
    setTextureCoordinatesTransform(QSGSimpleTextureNode::NoTransform);
    setFiltering(QSGTexture::Linear);
  }

  setRect(m_item->boundingRect());
}

void PhScene3dView::PhScene3dViewNode::render() {
  if (!m_sceneRenderer.isReady() || !m_scene3d) {
    return;
  }

  if (m_sceneRenderer.render(*m_scene3d)) {
    const PhImage *img = m_sceneRenderer.image();
    if (img) {
      QImage qimg(img->data(), img->width(), img->height(),
                  img->width() * 4, QImage::Format_RGBA8888);
      if (m_qsgTexture) {
        delete m_qsgTexture;
      }
      m_qsgTexture = m_window->createTextureFromImage(
          qimg, QQuickWindow::TextureIsOpaque);
      setTexture(m_qsgTexture);
    }
  }
}

static void registerQmlTypes_PhScene3dView() {
  qmlRegisterType<PhScene3dView>("Phantom", 1, 0, "PhScene3dView");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhScene3dView)

#include "PhScene3dView.moc"
