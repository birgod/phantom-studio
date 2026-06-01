#include "PhScene3dView.hpp"
#include "PhInputTranslator.hpp"
#include <PhCameraComponent3d.hpp>
#include <PhEngine.hpp>
#include <PhGraphicsServer.hpp>
#include <PhImage.hpp>
#include <PhNode3d.hpp>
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

  PhScene3dRenderer _sceneRenderer;
  QSGTexture *_qsgTexture = nullptr;
  PhScene3d *_scene3d = nullptr;
};

namespace {
bool hasGpuDevice() {
  auto *gs = PhEngine::getInstance().getSubsystem<PhGraphicsServer>();
  return gs && gs->getDevice();
}
} // namespace

// ---------------------------------------------------------------------------
// PhScene3dView
// ---------------------------------------------------------------------------
PhScene3dView::PhScene3dView(QQuickItem *parent) : QQuickItem(parent) {
  setFlag(QQuickItem::ItemHasContents, true);
  setAcceptedMouseButtons(Qt::AllButtons);
  setAcceptHoverEvents(true);
  connect(this, &QQuickItem::windowChanged, this,
          &PhScene3dView::handleWindowChanged);
}

PhScene3dView::~PhScene3dView() { releaseResources(); }

PhCameraControllerComponent3d *PhScene3dView::cameraController() const {
  if (!_cameraNode) return nullptr;
  return _cameraNode->getComponent<PhCameraControllerComponent3d>();
}

void PhScene3dView::setScene(PhScene3d *scene) {
  _scene = scene;
  if (_scene)
    _scene->setEditorOverlaysEnabled(true);
  update();
}

void PhScene3dView::setCameraNode(PhNode3d *node) {
  // Detach camera controller from old node
  if (_cameraNode && _cameraComponent)
    _cameraNode->detachComponent(_cameraComponent.get());

  _cameraNode = node;

  if (_cameraNode) {
    if (!_cameraComponent)
      _cameraComponent = std::make_shared<PhCameraControllerComponent3d>();
    _cameraNode->addComponent(_cameraComponent);
  }
}

void PhScene3dView::setTargetPosition(const PhVector3f &pos) {
  if (_cameraComponent)
    _cameraComponent->setTarget(pos);
}

void PhScene3dView::setSelectedNode(PhNode3d *node) {
  // Unregister from priority dispatch before detaching
  if (_gizmoComponent && _scene)
    _scene->removePriorityEventHandler(_gizmoComponent.get());

  if (_selectedNode && _gizmoComponent)
    _selectedNode->detachComponent(_gizmoComponent.get());

  _selectedNode = node;

  if (_selectedNode && _scene) {
    if (!_gizmoComponent)
      _gizmoComponent = std::make_shared<PhGizmoComponent3d>();
    _selectedNode->addComponent(_gizmoComponent);
    // Register as priority handler: gizmo runs before tree traversal,
    // so it always gets first chance at mouse events regardless of node order.
    _scene->addPriorityEventHandler(_gizmoComponent.get());
  }
  update();
}

int PhScene3dView::gizmoMode() const {
  return _gizmoComponent ? static_cast<int>(_gizmoComponent->getMode()) : 0;
}

void PhScene3dView::setGizmoMode(int mode) {
  if (!_gizmoComponent) return;
  auto m = static_cast<GizmoMode>(mode);
  if (_gizmoComponent->getMode() == m) return;
  _gizmoComponent->setMode(m);
  emit gizmoModeChanged();
  update();
}

void PhScene3dView::handleWindowChanged(QQuickWindow *window) {
  if (!window) return;
  connect(window, &QQuickWindow::beforeSynchronizing, this,
          &PhScene3dView::handleBeforeSynchronizing, Qt::DirectConnection);
  connect(window, &QQuickWindow::beforeRendering, this,
          &PhScene3dView::handleBeforeRendering, Qt::DirectConnection);
  connect(window, &QQuickWindow::sceneGraphInvalidated, this,
          &PhScene3dView::invalidateSceneGraph, Qt::DirectConnection);
}

void PhScene3dView::handleBeforeSynchronizing() {}

void PhScene3dView::handleBeforeRendering() {
  if (!hasGpuDevice() || !_node) return;
  window()->beginExternalCommands();
  _node->render();
  window()->endExternalCommands();
  update();
  window()->update();
}

QSGNode *PhScene3dView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) {
  if (!hasGpuDevice()) return oldNode;

  PhScene3dViewNode *node = static_cast<PhScene3dViewNode *>(oldNode);
  const QSize size = boundingRect().size().toSize();
  if (size.width() <= 0 || size.height() <= 0) {
    delete node; _node = nullptr; return nullptr;
  }
  if (!node) { node = new PhScene3dViewNode(this); _node = node; }
  if (_scene) _scene->flushPendingDeletions();
  node->setScene(_scene);
  node->sync();
  return node;
}

void PhScene3dView::geometryChange(const QRectF &newGeometry,
                                   const QRectF &oldGeometry) {
  QQuickItem::geometryChange(newGeometry, oldGeometry);
  if (newGeometry.size() != oldGeometry.size()) {
    auto w = static_cast<uint32_t>(newGeometry.width());
    auto h = static_cast<uint32_t>(newGeometry.height());
    // Dispatch viewport resize through scene (updates PhScene3d + CameraController)
    if (_scene)
      _scene->dispatchEvent(PhViewportResizeEvent{.width = w, .height = h});
    update();
  }
}

// ---------------------------------------------------------------------------
// Mouse / hover events — all dispatched through scene → onEvent() chain.
// No direct event-server push for input: camera component listens via onEvent.
// ---------------------------------------------------------------------------
void PhScene3dView::mousePressEvent(QMouseEvent *e) {
  if (_scene)
    _scene->dispatchEvent(
        PhInputTranslator::toPhMouseButtonEvent(e, PhMouseButtonEvent::Action::Press));
  grabMouse();
  setKeepMouseGrab(true);
  e->accept();
  update();
}

void PhScene3dView::mouseMoveEvent(QMouseEvent *e) {
  if (_scene)
    _scene->dispatchEvent(PhMouseMoveEvent{
        .x = static_cast<float>(e->position().x()),
        .y = static_cast<float>(e->position().y()),
        .dx = 0.0f, .dy = 0.0f});
  e->accept();
  update();
}

void PhScene3dView::mouseReleaseEvent(QMouseEvent *e) {
  if (_scene)
    _scene->dispatchEvent(
        PhInputTranslator::toPhMouseButtonEvent(e, PhMouseButtonEvent::Action::Release));
  if (e->buttons() == Qt::NoButton) {
    setKeepMouseGrab(false);
    ungrabMouse();
  }
  e->accept();
  update();
}

void PhScene3dView::hoverEnterEvent(QHoverEvent *) {
  if (auto *cc = cameraController()) cc->setInputActive(true);
}

void PhScene3dView::hoverLeaveEvent(QHoverEvent *) {
  if (auto *cc = cameraController()) cc->setInputActive(false);
}

void PhScene3dView::hoverMoveEvent(QHoverEvent *e) {
  // Dispatch for gizmo highlight; camera doesn't react to hover-only moves.
  if (_scene)
    _scene->dispatchEvent(PhMouseMoveEvent{
        .x = static_cast<float>(e->position().x()),
        .y = static_cast<float>(e->position().y()),
        .dx = 0.0f, .dy = 0.0f});
  update();
}

void PhScene3dView::wheelEvent(QWheelEvent *e) {
  if (_scene) {
    _scene->dispatchEvent(PhInputTranslator::toPhMouseScrollEvent(e));
    e->accept();
  }
  if (e->isAccepted()) update();
}

void PhScene3dView::invalidateSceneGraph() { _node = nullptr; }
void PhScene3dView::releaseResources() { _node = nullptr; }

// ---------------------------------------------------------------------------
// PhScene3dViewNode
// ---------------------------------------------------------------------------
PhScene3dView::PhScene3dViewNode::PhScene3dViewNode(QQuickItem *item)
    : _item(item) {
  _window = item->window();
}

PhScene3dView::PhScene3dViewNode::~PhScene3dViewNode() { delete _qsgTexture; }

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
  if (!_sceneRenderer.isReady() || !_scene3d) return;
  if (_sceneRenderer.render(*_scene3d)) {
    const PhImage *img = _sceneRenderer.image();
    if (img) {
      QImage qimg(img->data(), img->width(), img->height(), img->width() * 4,
                  QImage::Format_RGBA8888);
      delete _qsgTexture;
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
