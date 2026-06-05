#include "PhScene2dView.hpp"
#include "PhInputTranslator.hpp"
#include <PhAssetServer.hpp>
#include <PhCommandServer.hpp>
#include <PhInsertNodeCommand.hpp>
#include <PhEngine.hpp>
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
PhScene2dView::PhScene2dView(QQuickItem *parent) : PhSceneView(parent) {}

PhScene2dView::~PhScene2dView() = default;

void PhScene2dView::setScene(PhScene *scene) {
  if (_scene2d && _canvasController)
    _scene2d->getRootNode()->removeComponent(_canvasController.get());

  _scene2d = static_cast<PhScene2d *>(scene);

  if (_scene2d) {
    if (!_canvasController)
      _canvasController = std::make_shared<PhCanvasControllerComponent2d>();
    _scene2d->getRootNode()->addComponent(_canvasController);
  }

  PhSceneView::setScene(scene);
}

void PhScene2dView::setScene(PhScene2d *scene) {
  setScene(static_cast<PhScene *>(scene));
}

void PhScene2dView::setSelectedNode(PhNode2d *node) {
  if (_gizmoComponent && _scene2d)
    _scene2d->removePriorityEventHandler(_gizmoComponent.get());
  if (_selectedNode && _gizmoComponent)
    _selectedNode->removeComponent(_gizmoComponent.get());

  _selectedNode = node;

  if (_selectedNode && _scene2d) {
    if (!_gizmoComponent)
      _gizmoComponent = std::make_shared<PhGizmoComponent2d>();
    _selectedNode->addComponent(_gizmoComponent);
    _scene2d->addPriorityEventHandler(_gizmoComponent.get());
  }
  update();
}

PhNode2d *PhScene2dView::selectedNode() const { return _selectedNode; }

float PhScene2dView::viewZoom() const {
  return _scene2d ? _scene2d->getViewZoom() : 1.0f;
}

QPointF PhScene2dView::viewOffset() const {
  return _scene2d
      ? QPointF(_scene2d->getViewOffsetX(), _scene2d->getViewOffsetY())
      : QPointF(0, 0);
}

void PhScene2dView::resetView() {
  if (_scene2d) {
    _scene2d->setViewZoom(1.0f);
    _scene2d->setViewOffset(0.0f, 0.0f);
    emit viewChanged();
    update();
  }
}

QPointF PhScene2dView::viewportToCanvas(const QPointF &vp) const {
  if (!_scene2d) return {};
  float vpCx = static_cast<float>(width()) * 0.5f;
  float vpCy = static_cast<float>(height()) * 0.5f;
  float z = _scene2d->getViewZoom();
  float ox = _scene2d->getViewOffsetX(), oy = _scene2d->getViewOffsetY();
  float cx = (static_cast<float>(vp.x()) - vpCx - ox) / z +
             _scene2d->getCanvasWidth() * 0.5f;
  float cy = -((static_cast<float>(vp.y()) - vpCy - oy) / z) +
             _scene2d->getCanvasHeight() * 0.5f;
  return {static_cast<qreal>(cx), static_cast<qreal>(cy)};
}

PhNode2d *PhScene2dView::hitTestNodes(const QPointF &canvasPos) const {
  if (!_scene2d) return nullptr;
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

  test(_scene2d->getRootNode());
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
// PhSceneView virtual hooks
// ---------------------------------------------------------------------------
void PhScene2dView::onViewportResized(uint32_t w, uint32_t h) {
  if (_scene2d) _scene2d->setViewportSize(static_cast<int>(w), static_cast<int>(h));
}

void PhScene2dView::onHoverEntered() {
  if (_canvasController) _canvasController->setInputActive(true);
}

void PhScene2dView::onHoverLeft() {
  if (_canvasController) _canvasController->setInputActive(false);
}

void PhScene2dView::onHoverMoved(float /*x*/, float /*y*/) {
  if (_gizmoComponent)
    setCursor(cursorForHandle(_gizmoComponent->getHighlightHandle()));
  else
    setCursor(Qt::ArrowCursor);
}

void PhScene2dView::onAfterMousePress(QMouseEvent *e, bool consumed) {
  if (!consumed && e->button() == Qt::LeftButton) {
    QPointF canvasPos = viewportToCanvas(e->position());
    PhNode2d *hit = hitTestNodes(canvasPos);
    if (hit != _selectedNode) {
      setSelectedNode(hit);
      emit nodeSelected(hit);
    }
  }
  emit viewChanged();
}

void PhScene2dView::onAfterMouseMove(QMouseEvent *) { emit viewChanged(); }
void PhScene2dView::onAfterMouseRelease(QMouseEvent *) { emit viewChanged(); }
void PhScene2dView::onAfterWheelScroll() { emit viewChanged(); }

void PhScene2dView::onPreRender() {
  if (_sceneNode) _sceneNode->updateTextures();
}

void PhScene2dView::doRender() {
  if (_sceneNode) _sceneNode->render();
}

QSGNode *PhScene2dView::doUpdatePaintNode(QSGNode *oldNode) {
  QSGNode *root = oldNode;
  if (!root) {
    root = new QSGNode();
    auto *sceneNode = new PhScene2dViewNode(this);
    root->appendChildNode(sceneNode);
    _sceneNode = sceneNode;
  }

  _sceneNode->setScene(_scene2d);
  _sceneNode->sync(QRectF(0, 0, width(), height()));
  return root;
}

void PhScene2dView::doInvalidateSceneGraph() { _sceneNode = nullptr; }

// ---------------------------------------------------------------------------
// Drop asset
// ---------------------------------------------------------------------------
void PhScene2dView::dropAsset(const QString &assetPath, qreal vpX, qreal vpY) {
  if (!_scene2d) return;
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
  auto node = std::make_unique<PhNode2d>(nodeName);
  node->setPosition(PhVector2f(static_cast<float>(canvasPos.x()),
                               static_cast<float>(canvasPos.y())));
  node->setSize(PhVector2f(static_cast<float>(image->width()),
                           static_cast<float>(image->height())));

  auto sprite = std::make_shared<PhSpriteRendererComponent2d>();
  sprite->setOwnedTexture(texture);
  sprite->setTextureAssetPath(assetPath.toStdString());
  node->addComponent(sprite);

  PhNode2d *nodePtr = node.get();
  if (auto *cs = engine.getSubsystem<PhCommandServer>()) {
    cs->execute(std::make_unique<PhInsertNodeCommand<PhNode2d>>(
        _scene2d->getRootNode(), std::move(node), "Add Sprite"));
  } else {
    _scene2d->getRootNode()->addChild(node.release());
  }
  if (_scene2d->getSceneState() == PhScene::SceneState::Running)
    nodePtr->start();

  setSelectedNode(nodePtr);
  emit nodeSelected(nodePtr);
  update();
}

// ---------------------------------------------------------------------------
// PhScene2dViewNode
// ---------------------------------------------------------------------------
PhScene2dView::PhScene2dViewNode::PhScene2dViewNode(QQuickItem *item)
    : _item(item), _window(item->window()) {}

PhScene2dView::PhScene2dViewNode::~PhScene2dViewNode() { delete _qsgTexture; }

QSGTexture *PhScene2dView::PhScene2dViewNode::texture() const {
  return QSGSimpleTextureNode::texture();
}

void PhScene2dView::PhScene2dViewNode::setScene(PhScene2d *scene) {
  _scene2d = scene;
}

void PhScene2dView::PhScene2dViewNode::sync(const QRectF &viewportRect) {
  if (!_scene2d) return;
  int vpW = static_cast<int>(viewportRect.width());
  int vpH = static_cast<int>(viewportRect.height());
  _sceneRenderer.setSize(vpW, vpH);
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
