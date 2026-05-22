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
  QQuickItem *_item;
  QQuickWindow *_window;
  qreal _dpr = 1.0;

  // Owns render target + CPU image for readback
  PhScene3dRenderer _sceneRenderer;

  QSGTexture *_qsgTexture = nullptr;

  // Non-owning pointer to the scene set from outside
  PhScene3d *_scene3d = nullptr;
};

namespace {
bool hasGpuDevice() {
  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
  return gs && gs->getDevice();
}
} // namespace

PhScene3dView::PhScene3dView(QQuickItem *parent) : QQuickItem(parent) {
  setFlag(QQuickItem::ItemHasContents, true);
  setAcceptedMouseButtons(Qt::AllButtons);
  setAcceptHoverEvents(false);
  _cameraController = new PhEditorCameraController(this);
  connect(this, &QQuickItem::windowChanged, this,
          &PhScene3dView::handleWindowChanged);
}

PhScene3dView::~PhScene3dView() { releaseResources(); }

void PhScene3dView::setScene(PhScene3d *scene) {
  _scene = scene;
  update();
}

void PhScene3dView::setCameraNode(PhNode3d *node) {
  _cameraController->setCameraNode(node);
}

void PhScene3dView::setTargetPosition(const PhVector3f &pos) {
  _cameraController->setTargetPosition(pos);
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

void PhScene3dView::handleBeforeSynchronizing() {}

void PhScene3dView::handleBeforeRendering() {
  if (!hasGpuDevice() || !_node) {
    return;
  }

  window()->beginExternalCommands();
  _node->render();
  window()->endExternalCommands();

  // Keep continuous rendering for live scene updates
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
    _node = nullptr;
    return nullptr;
  }

  if (!node) {
    node = new PhScene3dViewNode(this);
    _node = node;
  }

  // Flush deferred node deletions before render thread resumes (safe sync
  // point)
  if (_scene)
    _scene->flushPendingDeletions();

  // Called with main thread blocked — safe to pass scene to render node
  node->setScene(_scene);
  node->sync();
  return node;
}

void PhScene3dView::geometryChange(const QRectF &newGeometry,
                                   const QRectF &oldGeometry) {
  QQuickItem::geometryChange(newGeometry, oldGeometry);
  if (newGeometry.size() != oldGeometry.size()) {
    _cameraController->resize(int(newGeometry.width()),
                              int(newGeometry.height()));
    update();
  }
}

void PhScene3dView::mousePressEvent(QMouseEvent *e) {
  _cameraController->mousePressEvent(e);
  if (_cameraController->isDragging()) {
    grabMouse();
    setKeepMouseGrab(true);
    e->accept();
    update();
  }
}

void PhScene3dView::mouseMoveEvent(QMouseEvent *e) {
  _cameraController->mouseMoveEvent(e);
  if (_cameraController->isDragging()) {
    e->accept();
    update();
  }
}

void PhScene3dView::mouseReleaseEvent(QMouseEvent *e) {
  _cameraController->mouseReleaseEvent(e);
  if (!_cameraController->isDragging()) {
    setKeepMouseGrab(false);
    ungrabMouse();
  }
  if (e->isAccepted())
    update();
}

void PhScene3dView::wheelEvent(QWheelEvent *e) {
  _cameraController->wheelEvent(e);
  if (e->isAccepted())
    update();
}

void PhScene3dView::invalidateSceneGraph() {
  _node = nullptr; // Node is deleted by scene graph
}

void PhScene3dView::releaseResources() {
  _node = nullptr; // Node is owned by scene graph
}

PhScene3dView::PhScene3dViewNode::PhScene3dViewNode(QQuickItem *item)
    : _item(item) {
  _window = item->window();
}

PhScene3dView::PhScene3dViewNode::~PhScene3dViewNode() {
  if (_qsgTexture) {
    delete _qsgTexture;
    _qsgTexture = nullptr;
  }
}

QSGTexture *PhScene3dView::PhScene3dViewNode::texture() const {
  return QSGSimpleTextureNode::texture();
}

void PhScene3dView::PhScene3dViewNode::setScene(PhScene3d *scene) {
  _scene3d = scene;
}

void PhScene3dView::PhScene3dViewNode::sync() {
  _dpr = _window->effectiveDevicePixelRatio();
  const QSize newSize =
      (QSizeF(_item->width(), _item->height()) * _dpr).toSize();

  _sceneRenderer.setClearColor(PhColor(0.1f, 0.1f, 0.2f, 1.0f));
  _sceneRenderer.setSize(newSize.width(), newSize.height());

  const PhImage *img = _sceneRenderer.image();
  if (img && img->isValid()) {
    QImage qimg(img->data(), img->width(), img->height(), img->width() * 4,
                QImage::Format_RGBA8888);
    delete _qsgTexture;
    _qsgTexture =
        _window->createTextureFromImage(qimg, QQuickWindow::TextureIsOpaque);
    setTexture(_qsgTexture);
    setTextureCoordinatesTransform(QSGSimpleTextureNode::NoTransform);
    setFiltering(QSGTexture::Linear);
  }

  setRect(_item->boundingRect());
}

void PhScene3dView::PhScene3dViewNode::render() {
  if (!_sceneRenderer.isReady() || !_scene3d) {
    return;
  }

  if (_sceneRenderer.render(*_scene3d)) {
    const PhImage *img = _sceneRenderer.image();
    if (img) {
      QImage qimg(img->data(), img->width(), img->height(), img->width() * 4,
                  QImage::Format_RGBA8888);
      if (_qsgTexture) {
        delete _qsgTexture;
      }
      _qsgTexture =
          _window->createTextureFromImage(qimg, QQuickWindow::TextureIsOpaque);
      setTexture(_qsgTexture);
    }
  }
}

static void registerQmlTypes_PhScene3dView() {
  qmlRegisterType<PhScene3dView>("Phantom", 1, 0, "PhScene3dView");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhScene3dView)

#include "PhScene3dView.moc"
