#include "PhScene2dView.hpp"
#include "PhInputTranslator.hpp"
#include <PhAssetServer.hpp>
#include <PhCommandServer.hpp>
#include <PhEngine.hpp>
#include <PhGraphicsServer.hpp>
#include <PhImage.hpp>
#include <PhImageTexture.hpp>
#include <PhNode2d.hpp>
#include <PhResourceServer.hpp>
#include <PhScene2d.hpp>
#include <PhScene2dRenderer.hpp>
#include <PhSpriteRendererComponent2d.hpp>
#include <PhTexture.hpp>
#include <QCoreApplication>
#include <QFileInfo>
#include <QMouseEvent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QWheelEvent>

// ---------------------------------------------------------------------------
// PhScene2dViewNode
// ---------------------------------------------------------------------------
class PhScene2dView::PhScene2dViewNode : public QSGTextureProvider,
                                         public QSGSimpleTextureNode {
  Q_OBJECT

public:
  explicit PhScene2dViewNode(QQuickItem *item);
  ~PhScene2dViewNode() override;

  QSGTexture *texture() const override;
  void setScene(PhScene2d *scene);
  void sync(const QRectF &viewportRect);
  void updateTextures();
  void render();

private:
  QQuickItem *_item;
  QQuickWindow *_window;
  PhScene2dRenderer _sceneRenderer;
  QSGTexture *_qsgTexture = nullptr;
  PhScene2d *_scene2d = nullptr;
};

// ---------------------------------------------------------------------------
// PhScene2dView
// ---------------------------------------------------------------------------
namespace {
bool hasGpuDevice() {
  auto *gs = PhEngine::getInstance().getSubsystem<PhGraphicsServer>();
  return gs && gs->getDevice();
}
} // namespace

PhScene2dView::PhScene2dView(QQuickItem *parent) : QQuickItem(parent) {
  setFlag(QQuickItem::ItemHasContents, true);
  setAcceptedMouseButtons(Qt::AllButtons);
  setAcceptHoverEvents(true);
  connect(this, &QQuickItem::windowChanged, this,
          &PhScene2dView::handleWindowChanged);
}

PhScene2dView::~PhScene2dView() { releaseResources(); }

void PhScene2dView::setScene(PhScene2d *scene) {
  // Detach canvas controller from old scene
  if (_scene && _canvasController)
    _scene->getRootNode()->removeComponent(_canvasController.get());

  _scene = scene;

  if (_scene) {
    if (!_canvasController)
      _canvasController = std::make_shared<PhCanvasControllerComponent2d>();
    _scene->getRootNode()->addComponent(_canvasController);
  }
  update();
}

void PhScene2dView::setSelectedNode(PhNode2d *node) {
  if (_gizmoComponent && _scene)
    _scene->removePriorityEventHandler(_gizmoComponent.get());
  if (_selectedNode && _gizmoComponent)
    _selectedNode->removeComponent(_gizmoComponent.get());

  _selectedNode = node;

  if (_selectedNode && _scene) {
    if (!_gizmoComponent)
      _gizmoComponent = std::make_shared<PhGizmoComponent2d>();
    _selectedNode->addComponent(_gizmoComponent);
    _scene->addPriorityEventHandler(_gizmoComponent.get());
  }
  update();
}

PhNode2d *PhScene2dView::selectedNode() const { return _selectedNode; }

float PhScene2dView::viewZoom() const {
  return _scene ? _scene->getViewZoom() : 1.0f;
}

QPointF PhScene2dView::viewOffset() const {
  return _scene
      ? QPointF(_scene->getViewOffsetX(), _scene->getViewOffsetY())
      : QPointF(0, 0);
}

void PhScene2dView::resetView() {
  if (_scene) {
    _scene->setViewZoom(1.0f);
    _scene->setViewOffset(0.0f, 0.0f);
    emit viewChanged();
    update();
  }
}

QPointF PhScene2dView::viewportToCanvas(const QPointF &vp) const {
  if (!_scene) return {};
  float vpCx = static_cast<float>(width()) * 0.5f;
  float vpCy = static_cast<float>(height()) * 0.5f;
  float z = _scene->getViewZoom();
  float ox = _scene->getViewOffsetX(), oy = _scene->getViewOffsetY();
  float cx = (static_cast<float>(vp.x()) - vpCx - ox) / z +
             _scene->getCanvasWidth() * 0.5f;
  float cy = -((static_cast<float>(vp.y()) - vpCy - oy) / z) +
             _scene->getCanvasHeight() * 0.5f;
  return {static_cast<qreal>(cx), static_cast<qreal>(cy)};
}

PhNode2d *PhScene2dView::hitTestNodes(const QPointF &canvasPos) const {
  if (!_scene) return nullptr;
  float cx = static_cast<float>(canvasPos.x());
  float cy = static_cast<float>(canvasPos.y());
  PhNode2d *result = nullptr;
  int topZ = std::numeric_limits<int>::min();

  std::function<void(PhNode2d *)> test = [&](PhNode2d *node) {
    if (!node || !node->isActiveInHierarchy()) return;
    if (node->hasFlag(PhNode2dFlag::NotSelectable) ||
        node->hasFlag(PhNode2dFlag::HiddenInHierarchy)) return;
    const auto &pos = node->position();
    const auto &sz = node->size();
    const auto &sc = node->scale();
    const auto &piv = node->pivot();
    float rot = node->rotation();
    float ex = sz.x() * sc.x(), ey = sz.y() * sc.y();
    float dx = cx - pos.x(), dy = cy - pos.y();
    float rad = -rot * static_cast<float>(M_PI) / 180.0f;
    float lx = dx * std::cos(rad) - dy * std::sin(rad);
    float ly = dx * std::sin(rad) + dy * std::cos(rad);
    if (lx >= -piv.x() * ex && lx <= (1 - piv.x()) * ex &&
        ly >= -piv.y() * ey && ly <= (1 - piv.y()) * ey) {
      if (node->zOrder() > topZ || !result) {
        topZ = node->zOrder();
        result = node;
      }
    }
    for (size_t i = 0; i < node->getChildCount(); ++i)
      test(node->getChild(i));
  };

  test(_scene->getRootNode());
  return result;
}

Qt::CursorShape PhScene2dView::cursorForHandle(GizmoHandle2d h) const {
  switch (h) {
  case GizmoHandle2d::RotateHandle: return Qt::CrossCursor;
  case GizmoHandle2d::TL: case GizmoHandle2d::BR: return Qt::SizeFDiagCursor;
  case GizmoHandle2d::TR: case GizmoHandle2d::BL: return Qt::SizeBDiagCursor;
  case GizmoHandle2d::TC: case GizmoHandle2d::BC: return Qt::SizeVerCursor;
  case GizmoHandle2d::ML: case GizmoHandle2d::MR: return Qt::SizeHorCursor;
  case GizmoHandle2d::Body: return Qt::SizeAllCursor;
  default: return Qt::ArrowCursor;
  }
}

// ---------------------------------------------------------------------------
// Window / rendering
// ---------------------------------------------------------------------------
void PhScene2dView::handleWindowChanged(QQuickWindow *window) {
  if (!window) return;
  connect(window, &QQuickWindow::beforeSynchronizing, this,
          &PhScene2dView::handleBeforeSynchronizing, Qt::DirectConnection);
  connect(window, &QQuickWindow::beforeRendering, this,
          &PhScene2dView::handleBeforeRendering, Qt::DirectConnection);
  connect(window, &QQuickWindow::sceneGraphInvalidated, this,
          &PhScene2dView::invalidateSceneGraph, Qt::DirectConnection);
}

void PhScene2dView::handleBeforeSynchronizing() {}

void PhScene2dView::handleBeforeRendering() {
  if (!hasGpuDevice() || !_sceneNode) return;
  _sceneNode->updateTextures();
  window()->beginExternalCommands();
  _sceneNode->render();
  window()->endExternalCommands();
  update();
  window()->update();
}

QSGNode *PhScene2dView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) {
  if (!hasGpuDevice()) return oldNode;

  const QSize size = boundingRect().size().toSize();
  if (size.width() <= 0 || size.height() <= 0) {
    delete oldNode; _sceneNode = nullptr; return nullptr;
  }

  QSGNode *root = oldNode;
  if (!root) {
    root = new QSGNode();
    auto *sceneNode = new PhScene2dViewNode(this);
    root->appendChildNode(sceneNode);
    _sceneNode = sceneNode;
  }

  if (_scene) _scene->flushPendingDeletions();

  QRectF viewportRect(0, 0, width(), height());

  _sceneNode->setScene(_scene);
  _sceneNode->sync(viewportRect);
  return root;
}

void PhScene2dView::geometryChange(const QRectF &newGeometry,
                                   const QRectF &oldGeometry) {
  QQuickItem::geometryChange(newGeometry, oldGeometry);
  if (newGeometry.size() != oldGeometry.size()) {
    if (_scene)
      _scene->setViewportSize(static_cast<int>(newGeometry.width()),
                              static_cast<int>(newGeometry.height()));
    update();
  }
}

// ---------------------------------------------------------------------------
// Mouse / hover events — all through dispatchEvent
// ---------------------------------------------------------------------------
void PhScene2dView::mousePressEvent(QMouseEvent *e) {
  if (_scene) {
    bool consumed = _scene->dispatchEvent(
        PhInputTranslator::toPhMouseButtonEvent(e, PhMouseButtonEvent::Action::Press));

    if (!consumed && e->button() == Qt::LeftButton) {
      // No gizmo consumed: try node selection
      QPointF canvasPos = viewportToCanvas(e->position());
      PhNode2d *hit = hitTestNodes(canvasPos);
      if (hit != _selectedNode) {
        setSelectedNode(hit);
        emit nodeSelected(hit);
      }
    }
    emit viewChanged();
  }
  grabMouse();
  setKeepMouseGrab(true);
  e->accept();
  update();
}

void PhScene2dView::mouseMoveEvent(QMouseEvent *e) {
  if (_scene) {
    _scene->dispatchEvent(PhMouseMoveEvent{
        .x = static_cast<float>(e->position().x()),
        .y = static_cast<float>(e->position().y()),
        .dx = 0.0f, .dy = 0.0f});
    emit viewChanged();
  }
  e->accept();
  update();
}

void PhScene2dView::mouseReleaseEvent(QMouseEvent *e) {
  if (_scene) {
    _scene->dispatchEvent(
        PhInputTranslator::toPhMouseButtonEvent(e, PhMouseButtonEvent::Action::Release));
    emit viewChanged();
  }
  if (e->buttons() == Qt::NoButton) {
    setKeepMouseGrab(false);
    ungrabMouse();
  }
  e->accept();
  update();
}

void PhScene2dView::hoverEnterEvent(QHoverEvent *) {
  if (_canvasController) _canvasController->setInputActive(true);
}

void PhScene2dView::hoverLeaveEvent(QHoverEvent *) {
  if (_canvasController) _canvasController->setInputActive(false);
}

void PhScene2dView::hoverMoveEvent(QHoverEvent *e) {
  if (_scene) {
    _scene->dispatchEvent(PhMouseMoveEvent{
        .x = static_cast<float>(e->position().x()),
        .y = static_cast<float>(e->position().y()),
        .dx = 0.0f, .dy = 0.0f});
  }
  // Update cursor from gizmo highlight
  if (_gizmoComponent)
    setCursor(cursorForHandle(_gizmoComponent->getHighlightHandle()));
  else
    setCursor(Qt::ArrowCursor);
  update();
}

void PhScene2dView::wheelEvent(QWheelEvent *e) {
  if (_scene) {
    _scene->dispatchEvent(PhInputTranslator::toPhMouseScrollEvent(e));
    emit viewChanged();
    e->accept();
  }
  if (e->isAccepted()) update();
}

// ---------------------------------------------------------------------------
// Drop asset
// ---------------------------------------------------------------------------
void PhScene2dView::dropAsset(const QString &assetPath, qreal vpX, qreal vpY) {
  if (!_scene) return;
  auto &engine = PhEngine::getInstance();
  auto *as = engine.getSubsystem<PhAssetServer>();
  if (!as) return;
  const PhAsset *asset = as->getByPath(assetPath.toStdString());
  if (!asset) return;

  std::string sourcePath = PhAssetServer::resolveSource(*asset);
  auto image = std::make_shared<PhImage>();
  if (!image->load(sourcePath.c_str()) || !image->isValid()) return;

  auto texture = std::make_shared<PhImageTexture>();
  texture->setImage(image);

  QPointF canvasPos = viewportToCanvas(QPointF(vpX, vpY));
  std::string nodeName = QFileInfo(assetPath).completeBaseName().toStdString();
  auto *node = new PhNode2d(nodeName);
  node->setPosition(PhVector2f(static_cast<float>(canvasPos.x()),
                               static_cast<float>(canvasPos.y())));
  node->setSize(PhVector2f(static_cast<float>(image->width()),
                           static_cast<float>(image->height())));

  auto sprite = std::make_shared<PhSpriteRendererComponent2d>();
  sprite->setOwnedTexture(texture);
  sprite->setTextureAssetPath(assetPath.toStdString());
  node->addComponent(sprite);

  _scene->getRootNode()->addChild(node);
  if (_scene->getSceneState() == PhScene::SceneState::Running)
    node->start();

  setSelectedNode(node);
  emit nodeSelected(node);
  update();
}

void PhScene2dView::invalidateSceneGraph() { _sceneNode = nullptr; }
void PhScene2dView::releaseResources() { _sceneNode = nullptr; }

// ---------------------------------------------------------------------------
// PhScene2dViewNode
// ---------------------------------------------------------------------------
PhScene2dView::PhScene2dViewNode::PhScene2dViewNode(QQuickItem *item)
    : _item(item), _window(item->window()) {}

PhScene2dView::PhScene2dViewNode::~PhScene2dViewNode() {
  delete _qsgTexture;
}

QSGTexture *PhScene2dView::PhScene2dViewNode::texture() const {
  return QSGSimpleTextureNode::texture();
}

void PhScene2dView::PhScene2dViewNode::setScene(PhScene2d *scene) {
  _scene2d = scene;
}

void PhScene2dView::PhScene2dViewNode::sync(const QRectF &viewportRect) {
  if (!_scene2d) return;

  // Render target is viewport-resolution; scene positions itself within it.
  int vpW = static_cast<int>(viewportRect.width());
  int vpH = static_cast<int>(viewportRect.height());
  _sceneRenderer.setSize(vpW, vpH);
  // Keep scene viewport size in sync so renderScene ortho matches render target.
  _scene2d->setViewportSize(vpW, vpH);
  _sceneRenderer.setClearColor(_scene2d->getClearColor());

  const PhImage *img = _sceneRenderer.image();
  if (img && img->isValid()) {
    QImage qimg(img->data(), img->width(), img->height(), img->width() * 4,
                QImage::Format_RGBA8888);
    delete _qsgTexture;
    _qsgTexture =
        _window->createTextureFromImage(qimg, QQuickWindow::TextureIsOpaque);
    setTexture(_qsgTexture);
    setFiltering(QSGTexture::Linear);
  }
  setRect(viewportRect);
}

void PhScene2dView::PhScene2dViewNode::updateTextures() {
  if (_scene2d) _scene2d->updateTextures();
}

void PhScene2dView::PhScene2dViewNode::render() {
  if (!_sceneRenderer.isReady() || !_scene2d) return;
  if (_sceneRenderer.render(*_scene2d)) {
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

static void registerQmlTypes_PhScene2dView() {
  qmlRegisterType<PhScene2dView>("Phantom", 1, 0, "PhScene2dView");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhScene2dView)

#include "PhScene2dView.moc"
