#include "PhScene3dView.hpp"
#include <PhCameraComponent3d.hpp>
#include <PhImage.hpp>
#include <PhNode3d.hpp>
#include <PhObjectRegistry.hpp>
#include <PhScene3d.hpp>
#include <PhScene3dRenderer.hpp>
#include <QCoreApplication>
#include <QMouseEvent>
#include <QPointer>
#include <QQmlEngine>
#include <QQuickWindow>
#include <vector>

class PhScene3dView::PhScene3dViewNode : public QSGTextureProvider,
                                         public QSGSimpleTextureNode {
  Q_OBJECT

public:
  PhScene3dViewNode(QQuickItem *item);
  ~PhScene3dViewNode() override;

  QSGTexture *texture() const override;
  void setScene(PhScene3d *scene);
  void setEditorView(PhCameraComponent3d *camera, PhNode3d *selectedNode);
  void sync();
  void render();

private:
  QQuickItem *_item;
  QQuickWindow *_window;
  qreal _dpr = 1.0;

  PhScene3dRenderer _sceneRenderer;
  QSGTexture *_qsgTexture = nullptr;
  PhScene3d *_scene3d = nullptr;
  PhCameraComponent3d *_camera = nullptr;
  PhNode3d *_selectedNode = nullptr;
};

// ---------------------------------------------------------------------------
// PhScene3dView
// ---------------------------------------------------------------------------
PhScene3dView::PhScene3dView(QQuickItem *parent) : PhSceneView(parent) {}

PhScene3dView::~PhScene3dView() = default;

PhCameraControllerComponent3d *PhScene3dView::cameraController() const {
  if (!_cameraNode)
    return nullptr;
  return _cameraNode->getComponent<PhCameraControllerComponent3d>();
}

PhCameraComponent3d *PhScene3dView::editorCamera() const {
  return _cameraNode ? _cameraNode->getComponent<PhCameraComponent3d>()
                     : nullptr;
}

void PhScene3dView::setScene(PhScene *scene) {
  auto *scene3d = static_cast<PhScene3d *>(scene);
  if (_scene3d != scene3d) {
    setSelectedNode(nullptr);
    setCameraNode(nullptr);
  }
  _scene3d = scene3d;
  PhSceneView::setScene(scene);
}

void PhScene3dView::setScene(PhScene3d *scene) {
  setScene(static_cast<PhScene *>(scene));
}

void PhScene3dView::setCameraNode(PhNode3d *node) {
  if (_cameraNode && _cameraComponent)
    _cameraNode->detachComponent(_cameraComponent.get());

  _cameraNode = node;

  if (_cameraNode) {
    if (!_cameraComponent)
      _cameraComponent = std::make_shared<PhCameraControllerComponent3d>();
    _cameraNode->addComponent(_cameraComponent);
    _cameraComponent->onEvent(
        PhViewportResizeEvent{.width = static_cast<uint32_t>(width()),
                              .height = static_cast<uint32_t>(height())});
  }

  if (_gizmoComponent)
    _gizmoComponent->setView(editorCamera(), static_cast<uint32_t>(width()),
                             static_cast<uint32_t>(height()));
}

void PhScene3dView::setTargetPosition(const PhVector3f &pos) {
  if (_cameraComponent)
    _cameraComponent->setTarget(pos);
}

void PhScene3dView::setSelectedNode(PhNode3d *node) {
  if (_gizmoComponent && _scene3d)
    _scene3d->removePriorityEventHandler(_gizmoComponent.get());
  if (_selectedNode && _gizmoComponent)
    _selectedNode->detachComponent(_gizmoComponent.get());

  _selectedNode = node;

  if (_selectedNode && _scene3d) {
    if (!_gizmoComponent)
      _gizmoComponent = std::make_shared<PhGizmoComponent3d>();
    _selectedNode->addComponent(_gizmoComponent);
    _gizmoComponent->setView(editorCamera(), static_cast<uint32_t>(width()),
                             static_cast<uint32_t>(height()));
    _scene3d->addPriorityEventHandler(_gizmoComponent.get());
  }
  update();
}

void PhScene3dView::setSelectionModel(PhSelectionModel *selection) {
  if (_selection == selection)
    return;
  if (_selection)
    disconnect(_selection, nullptr, this, nullptr);
  _selection = selection;
  if (_selection)
    connect(_selection, &PhSelectionModel::changed, this,
            &PhScene3dView::reflectSelection);
}

void PhScene3dView::reflectSelection(
    const PhSelectionModel::Selection &selection) {
  PhNode3d *node = (selection.kind == PhSelectionModel::Kind::Node3d &&
                    selection.scene == baseScene())
                       ? static_cast<PhNode3d *>(selection.object)
                       : nullptr;
  if (node != _selectedNode)
    setSelectedNode(node);
}

int PhScene3dView::gizmoMode() const {
  return _gizmoComponent ? static_cast<int>(_gizmoComponent->getMode()) : 0;
}

void PhScene3dView::setGizmoMode(int mode) {
  if (!_gizmoComponent)
    return;
  auto m = static_cast<GizmoMode>(mode);
  if (_gizmoComponent->getMode() == m)
    return;
  _gizmoComponent->setMode(m);
  emit gizmoModeChanged();
  update();
}

// ---------------------------------------------------------------------------
// PhSceneView virtual hooks
// ---------------------------------------------------------------------------
void PhScene3dView::onViewportResized(uint32_t w, uint32_t h) {
  if (!_scene3d)
    return;
  auto gizmo = _gizmoComponent;
  const auto camera = editorCamera()
                          ? editorCamera()->makeWeakRef<PhCameraComponent3d>()
                          : PhWeakRef<PhCameraComponent3d>{};
  postSceneTask([gizmo, camera, w, h](PhScene &scene) {
    scene.dispatchEvent(PhViewportResizeEvent{.width = w, .height = h});
    if (gizmo)
      gizmo->setView(camera.get(), w, h);
  });
}

void PhScene3dView::onHoverEntered() {
  auto controller = _cameraComponent;
  postSceneTask([controller](PhScene &) {
    if (controller)
      controller->setInputActive(true);
  });
}

void PhScene3dView::onHoverLeft() {
  auto controller = _cameraComponent;
  postSceneTask([controller](PhScene &) {
    if (controller)
      controller->setInputActive(false);
  });
}

void PhScene3dView::onHoverMoved(float /*x*/, float /*y*/) {
  auto gizmo = _gizmoComponent;
  QPointer<PhScene3dView> view(this);
  postSceneTask([view, gizmo](PhScene &) {
    const PhCursorShape cursor =
        gizmo ? gizmo->desiredCursor() : PhCursorShape::Default;
    if (view)
      QMetaObject::invokeMethod(
          view,
          [view, cursor] {
            if (view)
              view->setCursor(toQtCursor(cursor));
          },
          Qt::QueuedConnection);
  });
}

void PhScene3dView::onAfterMousePress(const PhMouseButtonEvent &event,
                                      bool consumed) {
  // Arm a pick only when the gizmo didn't grab the press and no camera-control
  // modifier is held (Shift pans, Alt is reserved); a plain left-drag orbits.
  _pressForSelect = !consumed &&
                    event.button == PhMouseButtonEvent::Button::Left &&
                    !(event.modifiers & (PhModShift | PhModAlt));
  if (_pressForSelect)
    _pressPos = QPointF(event.x, event.y);
}

void PhScene3dView::onAfterMouseRelease(const PhMouseButtonEvent &event) {
  if (!_pressForSelect || event.button != PhMouseButtonEvent::Button::Left)
    return;
  _pressForSelect = false;
  if (!_scene3d || !_selection)
    return;

  // Only a click (not an orbit drag) selects.
  const QPointF releasePos(event.x, event.y);
  const QPointF d = releasePos - _pressPos;
  if (qAbs(d.x()) + qAbs(d.y()) > 4.0)
    return;

  auto *cameraPtr = editorCamera();
  if (!cameraPtr)
    return;
  const auto camera = cameraPtr->makeWeakRef<PhCameraComponent3d>();
  const uint32_t viewportWidth = static_cast<uint32_t>(width());
  const uint32_t viewportHeight = static_cast<uint32_t>(height());
  QPointer<PhScene3dView> view(this);
  QPointer<PhSelectionModel> selection(_selection);
  postSceneTask([view, selection, camera, x = event.x, y = event.y,
                 viewportWidth, viewportHeight](PhScene &scene) {
    auto *cameraPtr = camera.get();
    if (!cameraPtr)
      return;
    auto &scene3d = static_cast<PhScene3d &>(scene);
    PhNode3d *hit =
        scene3d.pickNode(x, y, *cameraPtr, viewportWidth, viewportHeight,
                         static_cast<uint32_t>(PhNodeFlag::NotSelectable));
    const std::string hitId = hit ? hit->getId() : std::string{};
    if (view && selection)
      QMetaObject::invokeMethod(
          view,
          [view, selection, hitId] {
            if (!view || !selection)
              return;
            auto *hit =
                dynamic_cast<PhNode3d *>(PhObjectRegistry::resolve(hitId));
            if (hit)
              selection->select(PhSelectionModel::Kind::Node3d, hit,
                                view->baseScene());
            else
              selection->select(PhSelectionModel::Kind::Scene,
                                view->baseScene(), view->baseScene());
          },
          Qt::QueuedConnection);
  });
}

void PhScene3dView::doRender() {
  if (_node)
    _node->render();
}

QSGNode *PhScene3dView::doUpdatePaintNode(QSGNode *oldNode) {
  PhScene3dViewNode *node = static_cast<PhScene3dViewNode *>(oldNode);
  if (!node) {
    node = new PhScene3dViewNode(this);
    _node = node;
  }
  node->setScene(_scene3d);
  node->setEditorView(editorCamera(), _selectedNode);
  node->sync();
  return node;
}

void PhScene3dView::doInvalidateSceneGraph() { _node = nullptr; }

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

void PhScene3dView::PhScene3dViewNode::setEditorView(
    PhCameraComponent3d *camera, PhNode3d *selectedNode) {
  _camera = camera;
  _selectedNode = selectedNode;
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
  if (!_sceneRenderer.isReady() || !_scene3d || !_camera)
    return;
  std::vector<PhNode3d *> selectedNodes;
  if (_selectedNode)
    selectedNodes.push_back(_selectedNode);
  if (_sceneRenderer.renderEditor(*_scene3d, *_camera, selectedNodes)) {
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
