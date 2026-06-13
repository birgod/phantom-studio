#include "PhScene2dView.hpp"
#include "PhInputTranslator.hpp"
#include <PhAssetServer.hpp>
#include <PhCommandServer.hpp>
#include <PhEngine.hpp>
#include <PhImage.hpp>
#include <PhInsertNodeCommand.hpp>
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
    _pendingViewFit = true;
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
  // The selected node shows the gizmo instead of the hover highlight
  if (_scene2d && _scene2d->getHoverNode() == node)
    _scene2d->setHoverNode(nullptr);
  update();
}

PhNode2d *PhScene2dView::selectedNode() const { return _selectedNode; }

void PhScene2dView::setSelectionModel(PhSelectionModel *selection) {
  if (_selection == selection)
    return;
  if (_selection)
    disconnect(_selection, nullptr, this, nullptr);
  _selection = selection;
  if (_selection)
    connect(_selection, &PhSelectionModel::changed, this,
            &PhScene2dView::reflectSelection);
}

void PhScene2dView::reflectSelection(
    const PhSelectionModel::Selection &selection) {
  PhNode2d *node =
      (selection.kind == PhSelectionModel::Kind::Node2d &&
       selection.scene == baseScene())
          ? static_cast<PhNode2d *>(selection.object)
          : nullptr;
  if (node != _selectedNode)
    setSelectedNode(node);
}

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
    _scene2d->fitViewToCanvas();
    emit viewChanged();
    update();
  }
}

QPointF PhScene2dView::viewportToCanvas(const QPointF &vp) const {
  if (!_scene2d)
    return {};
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

PhNode2d *PhScene2dView::pickNode(const QPointF &viewportPos) const {
  if (!_scene2d)
    return nullptr;
  QPointF c = viewportToCanvas(viewportPos);
  return _scene2d->pickNode(
      {static_cast<float>(c.x()), static_cast<float>(c.y())},
      static_cast<uint32_t>(PhNode2dFlag::NotSelectable));
}

// ---------------------------------------------------------------------------
// PhSceneView virtual hooks
// ---------------------------------------------------------------------------
void PhScene2dView::onViewportResized(uint32_t w, uint32_t h) {
  if (!_scene2d)
    return;
  _scene2d->setViewportSize(static_cast<int>(w), static_cast<int>(h));

  // First display of an untouched scene: fit the canvas to the viewport.
  if (_pendingViewFit && w > 0 && h > 0) {
    _pendingViewFit = false;
    if (_scene2d->getViewZoom() == 1.0f && _scene2d->getViewOffsetX() == 0.0f &&
        _scene2d->getViewOffsetY() == 0.0f) {
      _scene2d->fitViewToCanvas();
      emit viewChanged();
    }
  }
}

void PhScene2dView::onHoverEntered() {
  if (_canvasController)
    _canvasController->setInputActive(true);
}

void PhScene2dView::onHoverLeft() {
  if (_canvasController)
    _canvasController->setInputActive(false);
  if (_scene2d && _scene2d->getHoverNode()) {
    _scene2d->setHoverNode(nullptr);
    update();
  }
}

void PhScene2dView::onHoverMoved(float x, float y) {
  setCursor(toQtCursor(_gizmoComponent ? _gizmoComponent->desiredCursor()
                                       : PhCursorShape::Default));

  if (!_scene2d)
    return;

  // Highlight the topmost layer under the mouse. Suppressed while the
  // gizmo is engaged and for the selected node (it shows the gizmo).
  PhNode2d *hit = nullptr;
  const bool gizmoBusy =
      _gizmoComponent &&
      (_gizmoComponent->isDragging() ||
       _gizmoComponent->getHighlightHandle() != GizmoHandle2d::None);
  if (!gizmoBusy)
    hit = pickNode(QPointF(x, y));
  if (hit == _selectedNode)
    hit = nullptr;

  if (hit != _scene2d->getHoverNode()) {
    _scene2d->setHoverNode(hit);
    update();
  }
}

void PhScene2dView::onAfterMousePress(QMouseEvent *e, bool consumed) {
  // Shift/Alt+Left pans the view; don't let it change the selection
  if (!consumed && e->button() == Qt::LeftButton &&
      !(e->modifiers() & (Qt::ShiftModifier | Qt::AltModifier)) && _selection) {
    PhNode2d *hit = pickNode(e->position());
    // Empty space picks the scene itself (clears the node, keeps the scene
    // section); the hub then drives setSelectedNode via reflectSelection.
    if (hit)
      _selection->select(PhSelectionModel::Kind::Node2d, hit, baseScene());
    else
      _selection->select(PhSelectionModel::Kind::Scene, baseScene(),
                         baseScene());
  }
  emit viewChanged();
}

void PhScene2dView::onAfterMouseMove(QMouseEvent *) { emit viewChanged(); }
void PhScene2dView::onAfterMouseRelease(QMouseEvent *) { emit viewChanged(); }
void PhScene2dView::onAfterWheelScroll() { emit viewChanged(); }

void PhScene2dView::onPreRender() {
  if (_sceneNode)
    _sceneNode->updateTextures();
}

void PhScene2dView::doRender() {
  if (_sceneNode)
    _sceneNode->render();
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
  if (!_scene2d)
    return;
  auto &engine = PhEngine::getInstance();
  auto *as = engine.getSubsystem<PhAssetServer>();
  if (!as)
    return;
  const PhAsset *asset = as->getByPath(assetPath.toStdString());
  if (!asset)
    return;

  // Open the asset as a managed resource so the sprite holds a serializable
  // texture reference (resolved back by id on load).
  auto *rs = engine.getSubsystem<PhResourceServer>();
  if (!rs || !as->openAsset(assetPath.toStdString(), rs))
    return;
  auto texture = std::dynamic_pointer_cast<PhTexture>(rs->getById(asset->id));
  if (!texture)
    return;

  // Native pixel size for the node (image loads lazily in the texture itself).
  std::string sourcePath = PhAssetServer::resolveSource(*asset);
  PhImage image;
  if (!image.load(sourcePath.c_str()) || !image.isValid())
    return;

  QPointF canvasPos = viewportToCanvas(QPointF(vpX, vpY));
  std::string nodeName = QFileInfo(assetPath).completeBaseName().toStdString();
  auto node = std::make_unique<PhNode2d>(nodeName);
  node->setPosition(PhVector2f(static_cast<float>(canvasPos.x()),
                               static_cast<float>(canvasPos.y())));
  node->setSize(PhVector2f(static_cast<float>(image.width()),
                           static_cast<float>(image.height())));

  auto sprite = std::make_shared<PhSpriteRendererComponent2d>();
  sprite->setTexture(texture);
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

  if (_selection)
    _selection->select(PhSelectionModel::Kind::Node2d, nodePtr, baseScene());
  else
    setSelectedNode(nodePtr);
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
  if (!_scene2d)
    return;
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
  if (_scene2d)
    _scene2d->updateTextures();
}

void PhScene2dView::PhScene2dViewNode::render() {
  if (!_sceneRenderer.isReady() || !_scene2d)
    return;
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
