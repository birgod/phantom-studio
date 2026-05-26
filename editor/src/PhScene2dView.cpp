#include "PhScene2dView.hpp"
#include "PhInputTranslator.hpp"
#include <PhAssetServer.hpp>
#include <PhEngine.hpp>
#include <PhEventServer.hpp>
#include <PhGraphicsServer.hpp>
#include <PhImage.hpp>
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
#include <cmath>

class PhScene2dView::PhScene2dViewNode : public QSGTextureProvider,
                                         public QSGSimpleTextureNode {
  Q_OBJECT

public:
  explicit PhScene2dViewNode(QQuickItem *item);
  ~PhScene2dViewNode() override;

  QSGTexture *texture() const override;
  void setScene(PhScene2d *scene);
  void sync(const QRectF &itemRect, float zoom, const QPointF &offset);
  void render();

private:
  QQuickItem *_item;
  QQuickWindow *_window;
  qreal _dpr = 1.0;

  PhScene2dRenderer _sceneRenderer;
  QSGTexture *_qsgTexture = nullptr;
  PhScene2d *_scene2d = nullptr;

  QRectF _canvasRect; // canvas rect in viewport coordinates
};

namespace {
bool hasGpuDevice() {
  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
  return gs && gs->getDevice();
}
} // namespace

PhScene2dView::PhScene2dView(QQuickItem *parent) : QQuickItem(parent) {
  setFlag(QQuickItem::ItemHasContents, true);
  setAcceptedMouseButtons(Qt::AllButtons);
  setAcceptHoverEvents(false);
  connect(this, &QQuickItem::windowChanged, this,
          &PhScene2dView::handleWindowChanged);
}

PhScene2dView::~PhScene2dView() { releaseResources(); }

void PhScene2dView::setScene(PhScene2d *scene) {
  _scene = scene;
  update();
}

void PhScene2dView::setSelectedNode(PhNode2d *node) {
  _selectedNode = node;
  update();
}

PhNode2d *PhScene2dView::selectedNode() const { return _selectedNode; }

float PhScene2dView::viewZoom() const { return _viewZoom; }

QPointF PhScene2dView::viewOffset() const { return _viewOffset; }

void PhScene2dView::resetView() {
  _viewZoom = 1.0f;
  _viewOffset = {0.0f, 0.0f};
  emit viewChanged();
  update();
}

void PhScene2dView::handleWindowChanged(QQuickWindow *window) {
  if (!window)
    return;
  connect(window, &QQuickWindow::beforeSynchronizing, this,
          &PhScene2dView::handleBeforeSynchronizing, Qt::DirectConnection);
  connect(window, &QQuickWindow::beforeRendering, this,
          &PhScene2dView::handleBeforeRendering, Qt::DirectConnection);
  connect(window, &QQuickWindow::sceneGraphInvalidated, this,
          &PhScene2dView::invalidateSceneGraph, Qt::DirectConnection);
}

void PhScene2dView::handleBeforeSynchronizing() {}

void PhScene2dView::handleBeforeRendering() {
  if (!hasGpuDevice() || !_node)
    return;
  window()->beginExternalCommands();
  _node->render();
  window()->endExternalCommands();
  update();
  window()->update();
}

QSGNode *PhScene2dView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) {
  if (!hasGpuDevice())
    return oldNode;

  PhScene2dViewNode *node = static_cast<PhScene2dViewNode *>(oldNode);
  const QSize size = boundingRect().size().toSize();

  if (size.width() <= 0 || size.height() <= 0) {
    delete node;
    _node = nullptr;
    return nullptr;
  }

  if (!node) {
    node = new PhScene2dViewNode(this);
    _node = node;
  }

  if (_scene)
    _scene->flushPendingDeletions();

  // Compute canvas rect in viewport coordinates
  float cw = _scene ? static_cast<float>(_scene->getCanvasWidth()) : 1920.0f;
  float ch = _scene ? static_cast<float>(_scene->getCanvasHeight()) : 1080.0f;
  float vpCx = static_cast<float>(width()) * 0.5f;
  float vpCy = static_cast<float>(height()) * 0.5f;
  float scaledW = cw * _viewZoom;
  float scaledH = ch * _viewZoom;
  QRectF canvasRect(vpCx - scaledW * 0.5f + _viewOffset.x(),
                    vpCy - scaledH * 0.5f + _viewOffset.y(), scaledW, scaledH);

  node->setScene(_scene);
  node->sync(canvasRect, _viewZoom, _viewOffset);
  return node;
}

void PhScene2dView::geometryChange(const QRectF &newGeometry,
                                   const QRectF &oldGeometry) {
  QQuickItem::geometryChange(newGeometry, oldGeometry);
  if (newGeometry.size() != oldGeometry.size())
    update();
}

QPointF PhScene2dView::viewportToCanvas(const QPointF &vp) const {
  float vpCx = static_cast<float>(width()) * 0.5f;
  float vpCy = static_cast<float>(height()) * 0.5f;
  float cx = (static_cast<float>(vp.x()) - vpCx - static_cast<float>(_viewOffset.x())) /
             _viewZoom +
             (_scene ? _scene->getCanvasWidth() * 0.5f : 0.0f);
  float cy = (static_cast<float>(vp.y()) - vpCy - static_cast<float>(_viewOffset.y())) /
             _viewZoom +
             (_scene ? _scene->getCanvasHeight() * 0.5f : 0.0f);
  return {static_cast<qreal>(cx), static_cast<qreal>(cy)};
}

PhNode2d *PhScene2dView::hitTest(const QPointF &canvasPos) const {
  if (!_scene)
    return nullptr;

  float cx = static_cast<float>(canvasPos.x());
  float cy = static_cast<float>(canvasPos.y());

  // Collect all visible nodes and test AABB, pick topmost (highest zOrder)
  PhNode2d *result = nullptr;
  int topZ = std::numeric_limits<int>::min();

  std::function<void(PhNode2d *)> test = [&](PhNode2d *node) {
    if (!node || !node->isActiveInHierarchy())
      return;
    if (node->hasFlag(PhNode2dFlag::NotSelectable) ||
        node->hasFlag(PhNode2dFlag::HiddenInHierarchy))
      return;

    const auto &pos = node->position();
    const auto &sz = node->size();
    const auto &piv = node->pivot();
    float left = pos.x() - piv.x() * sz.x();
    float top = pos.y() - piv.y() * sz.y();
    float right = left + sz.x();
    float bottom = top + sz.y();

    if (cx >= left && cx <= right && cy >= top && cy <= bottom) {
      if (node->zOrder() > topZ || result == nullptr) {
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

void PhScene2dView::mousePressEvent(QMouseEvent *e) {
  auto *es = PhEngine::getInstance().getServer<PhEventServer>();
  if (es)
    es->pushEvent(PhInputTranslator::toPhMouseButtonEvent(
        e, PhMouseButtonEvent::Action::Press));

  // Middle mouse or Alt+Left = pan
  if (e->button() == Qt::MiddleButton ||
      (e->button() == Qt::LeftButton &&
       e->modifiers() & Qt::AltModifier)) {
    _panning = true;
    _panStartMouse = e->position();
    _panStartOffset = _viewOffset;
    grabMouse();
    setKeepMouseGrab(true);
    e->accept();
    return;
  }

  if (e->button() == Qt::LeftButton) {
    QPointF canvasPos = viewportToCanvas(e->position());
    PhNode2d *hit = hitTest(canvasPos);

    if (hit != _selectedNode) {
      _selectedNode = hit;
      emit nodeSelected(_selectedNode);
      update();
    }

    if (_selectedNode) {
      _draggingNode = true;
      _dragStartMouse = canvasPos;
      _dragStartNodePos = QPointF(_selectedNode->position().x(),
                                   _selectedNode->position().y());
      grabMouse();
      setKeepMouseGrab(true);
    }
    e->accept();
  }
}

void PhScene2dView::mouseMoveEvent(QMouseEvent *e) {
  auto *es = PhEngine::getInstance().getServer<PhEventServer>();
  if (es)
    es->pushEvent(PhMouseMoveEvent{
        .x = static_cast<float>(e->position().x()),
        .y = static_cast<float>(e->position().y()),
        .dx = 0.0f,
        .dy = 0.0f,
    });

  if (_panning) {
    QPointF delta = e->position() - _panStartMouse;
    _viewOffset = _panStartOffset + delta;
    emit viewChanged();
    e->accept();
    update();
    return;
  }

  if (_draggingNode && _selectedNode) {
    QPointF canvasPos = viewportToCanvas(e->position());
    QPointF delta = canvasPos - _dragStartMouse;
    _selectedNode->setPosition(
        PhVector2f(static_cast<float>(_dragStartNodePos.x() + delta.x()),
                   static_cast<float>(_dragStartNodePos.y() + delta.y())));
    e->accept();
    update();
  }
}

void PhScene2dView::mouseReleaseEvent(QMouseEvent *e) {
  auto *es = PhEngine::getInstance().getServer<PhEventServer>();
  if (es)
    es->pushEvent(PhInputTranslator::toPhMouseButtonEvent(
        e, PhMouseButtonEvent::Action::Release));

  if (_panning) {
    _panning = false;
    setKeepMouseGrab(false);
    ungrabMouse();
    e->accept();
    return;
  }

  if (_draggingNode) {
    _draggingNode = false;
    setKeepMouseGrab(false);
    ungrabMouse();
    e->accept();
  }
}

void PhScene2dView::wheelEvent(QWheelEvent *e) {
  auto *es = PhEngine::getInstance().getServer<PhEventServer>();
  if (es)
    es->pushEvent(PhInputTranslator::toPhMouseScrollEvent(e));

  float delta = e->angleDelta().y() > 0 ? 1.1f : (1.0f / 1.1f);
  float newZoom = std::clamp(_viewZoom * delta, 0.05f, 32.0f);
  float ratio = newZoom / _viewZoom;
  _viewOffset = {_viewOffset.x() * ratio, _viewOffset.y() * ratio};
  _viewZoom = newZoom;
  emit viewChanged();
  e->accept();
  update();
}

void PhScene2dView::dropAsset(const QString &assetPath, qreal vpX, qreal vpY) {
  if (!_scene)
    return;

  auto &engine = PhEngine::getInstance();
  auto *as = engine.getServer<PhAssetServer>();
  if (!as)
    return;

  const PhAsset *asset = as->getByPath(assetPath.toStdString());
  if (!asset)
    return;

  std::string sourcePath = PhAssetServer::resolveSource(*asset);

  auto image = std::make_shared<PhImage>();
  if (!image->load(sourcePath.c_str()) || !image->isValid())
    return;

  auto texture = std::make_shared<PhTexture>();
  texture->setImage(image);

  QPointF canvasPos = viewportToCanvas(QPointF(vpX, vpY));

  std::string nodeName =
      QFileInfo(assetPath).completeBaseName().toStdString();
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

void PhScene2dView::invalidateSceneGraph() { _node = nullptr; }

void PhScene2dView::releaseResources() { _node = nullptr; }

// ---- PhScene2dViewNode ----

PhScene2dView::PhScene2dViewNode::PhScene2dViewNode(QQuickItem *item)
    : _item(item), _window(item->window()) {}

PhScene2dView::PhScene2dViewNode::~PhScene2dViewNode() {
  if (_qsgTexture) {
    delete _qsgTexture;
    _qsgTexture = nullptr;
  }
}

QSGTexture *PhScene2dView::PhScene2dViewNode::texture() const {
  return QSGSimpleTextureNode::texture();
}

void PhScene2dView::PhScene2dViewNode::setScene(PhScene2d *scene) {
  _scene2d = scene;
}

void PhScene2dView::PhScene2dViewNode::sync(const QRectF &canvasRect,
                                             float /*zoom*/,
                                             const QPointF & /*offset*/) {
  _dpr = _window->effectiveDevicePixelRatio();
  _canvasRect = canvasRect;

  if (!_scene2d)
    return;

  int cw = _scene2d->getCanvasWidth();
  int ch = _scene2d->getCanvasHeight();
  _sceneRenderer.setClearColor(_scene2d->getClearColor());
  _sceneRenderer.setSize(cw, ch);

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

  setRect(_canvasRect);
}

void PhScene2dView::PhScene2dViewNode::render() {
  if (!_sceneRenderer.isReady() || !_scene2d)
    return;

  if (_sceneRenderer.render(*_scene2d)) {
    const PhImage *img = _sceneRenderer.image();
    if (img) {
      QImage qimg(img->data(), img->width(), img->height(), img->width() * 4,
                  QImage::Format_RGBA8888);
      if (_qsgTexture)
        delete _qsgTexture;
      _qsgTexture =
          _window->createTextureFromImage(qimg, QQuickWindow::TextureIsOpaque);
      setTexture(_qsgTexture);
      setRect(_canvasRect);
    }
  }
}

static void registerQmlTypes_PhScene2dView() {
  qmlRegisterType<PhScene2dView>("Phantom", 1, 0, "PhScene2dView");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhScene2dView)

#include "PhScene2dView.moc"
