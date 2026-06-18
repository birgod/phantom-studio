#include "PhScene2dView.hpp"
#include "PhDragItem.hpp"
#include "PhInputTranslator.hpp"
#include <PhAssetInstancer.hpp>
#include <PhCommandServer.hpp>
#include <PhEngine.hpp>
#include <PhImage.hpp>
#include <PhInsertNodeCommand.hpp>
#include <PhNode2d.hpp>
#include <PhObjectRegistry.hpp>
#include <PhRef.hpp>
#include <PhScene2d.hpp>
#include <QCoreApplication>
#include <QImage>
#include <QMouseEvent>
#include <QPointer>
#include <QQmlEngine>
#include <QQuickWindow>

namespace {
PhVector2f sceneViewportToCanvas(const PhScene2d &scene, float x, float y) {
  const float vpCx = static_cast<float>(scene.getViewportWidth()) * 0.5f;
  const float vpCy = static_cast<float>(scene.getViewportHeight()) * 0.5f;
  const float zoom = scene.getViewZoom();
  const float canvasX = (x - vpCx - scene.getViewOffsetX()) / zoom +
                        static_cast<float>(scene.getCanvasWidth()) * 0.5f;
  const float canvasY = -((y - vpCy - scene.getViewOffsetY()) / zoom) +
                        static_cast<float>(scene.getCanvasHeight()) * 0.5f;
  return {canvasX, canvasY};
}
} // namespace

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
  void sync(const QRectF &viewportRect);

private:
  QQuickItem *_item;
  QQuickWindow *_window;
  QSGTexture *_qsgTexture = nullptr;
  uint64_t _frameIndex = 0;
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
  updateRuntimeRenderRequest();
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
  updateRuntimeRenderRequest();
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
  PhNode2d *node = (selection.kind == PhSelectionModel::Kind::Node2d &&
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
  QPointer<PhScene2dView> view(this);
  postSceneTask([view](PhScene &scene) {
    static_cast<PhScene2d &>(scene).fitViewToCanvas();
    if (view)
      QMetaObject::invokeMethod(
          view,
          [view] {
            if (!view)
              return;
            emit view->viewChanged();
            view->update();
          },
          Qt::QueuedConnection);
  });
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

// ---------------------------------------------------------------------------
// PhSceneView virtual hooks
// ---------------------------------------------------------------------------
void PhScene2dView::onViewportResized(uint32_t w, uint32_t h) {
  if (!_scene2d)
    return;
  const bool fitView = _pendingViewFit && w > 0 && h > 0;
  if (fitView)
    _pendingViewFit = false;

  QPointer<PhScene2dView> view(this);
  postSceneTask([view, w, h, fitView](PhScene &scene) {
    auto &scene2d = static_cast<PhScene2d &>(scene);
    scene2d.dispatchEvent(PhViewportResizeEvent{.width = w, .height = h});
    bool fitted = false;
    if (fitView && scene2d.getViewZoom() == 1.0f &&
        scene2d.getViewOffsetX() == 0.0f && scene2d.getViewOffsetY() == 0.0f) {
      scene2d.fitViewToCanvas();
      fitted = true;
    }
    if (fitted && view)
      QMetaObject::invokeMethod(
          view,
          [view] {
            if (view)
              emit view->viewChanged();
          },
          Qt::QueuedConnection);
  });
  updateRuntimeRenderRequest();
}

void PhScene2dView::onHoverEntered() {
  auto controller = _canvasController;
  postSceneTask([controller](PhScene &) {
    if (controller)
      controller->setInputActive(true);
  });
}

void PhScene2dView::onHoverLeft() {
  auto controller = _canvasController;
  postSceneTask([controller](PhScene &scene) {
    if (controller)
      controller->setInputActive(false);
    static_cast<PhScene2d &>(scene).setHoverNode(nullptr);
  });
  update();
}

void PhScene2dView::onHoverMoved(float x, float y) {
  if (!_scene2d)
    return;

  auto gizmo = _gizmoComponent;
  const std::string selectedId =
      _selectedNode ? _selectedNode->getId() : std::string{};
  QPointer<PhScene2dView> view(this);
  postSceneTask([view, gizmo, selectedId, x, y](PhScene &scene) {
    auto &scene2d = static_cast<PhScene2d &>(scene);
    PhNode2d *hit = nullptr;
    const bool gizmoBusy =
        gizmo && (gizmo->isDragging() ||
                  gizmo->getHighlightHandle() != GizmoHandle2d::None);
    if (!gizmoBusy)
      hit =
          scene2d.pickNode(sceneViewportToCanvas(scene2d, x, y),
                           static_cast<uint32_t>(PhNode2dFlag::NotSelectable));
    if (hit && hit->getId() == selectedId)
      hit = nullptr;
    if (hit != scene2d.getHoverNode())
      scene2d.setHoverNode(hit);

    const PhCursorShape cursor =
        gizmo ? gizmo->desiredCursor() : PhCursorShape::Default;
    if (view)
      QMetaObject::invokeMethod(
          view,
          [view, cursor] {
            if (!view)
              return;
            view->setCursor(toQtCursor(cursor));
            view->update();
          },
          Qt::QueuedConnection);
  });
}

void PhScene2dView::onAfterMousePress(const PhMouseButtonEvent &event,
                                      bool consumed) {
  // Shift/Alt+Left pans the view; don't let it change the selection
  if (!consumed && event.button == PhMouseButtonEvent::Button::Left &&
      !(event.modifiers & (PhModShift | PhModAlt)) && _selection) {
    QPointer<PhScene2dView> view(this);
    QPointer<PhSelectionModel> selection(_selection);
    postSceneTask([view, selection, x = event.x, y = event.y](PhScene &scene) {
      auto &scene2d = static_cast<PhScene2d &>(scene);
      PhNode2d *hit =
          scene2d.pickNode(sceneViewportToCanvas(scene2d, x, y),
                           static_cast<uint32_t>(PhNode2dFlag::NotSelectable));
      const std::string hitId = hit ? hit->getId() : std::string{};
      if (view && selection)
        QMetaObject::invokeMethod(
            view,
            [view, selection, hitId] {
              if (!view || !selection)
                return;
              auto *hit =
                  dynamic_cast<PhNode2d *>(PhObjectRegistry::resolve(hitId));
              if (hit)
                selection->select(PhSelectionModel::Kind::Node2d, hit,
                                  view->baseScene());
              else
                selection->select(PhSelectionModel::Kind::Scene,
                                  view->baseScene(), view->baseScene());
            },
            Qt::QueuedConnection);
    });
  }
  emit viewChanged();
}

void PhScene2dView::onAfterMouseMove() { emit viewChanged(); }
void PhScene2dView::onAfterMouseRelease(const PhMouseButtonEvent &) {
  emit viewChanged();
}
void PhScene2dView::onAfterWheelScroll() { emit viewChanged(); }

void PhScene2dView::onRuntimeChanged() { updateRuntimeRenderRequest(); }
void PhScene2dView::onPreRender() {}

void PhScene2dView::doRender() {}

QSGNode *PhScene2dView::doUpdatePaintNode(QSGNode *oldNode) {
  QSGNode *root = oldNode;
  if (!root) {
    root = new QSGNode();
    auto *sceneNode = new PhScene2dViewNode(this);
    root->appendChildNode(sceneNode);
    _sceneNode = sceneNode;
  }

  _sceneNode->sync(QRectF(0, 0, width(), height()));
  return root;
}

void PhScene2dView::doInvalidateSceneGraph() { _sceneNode = nullptr; }

void PhScene2dView::updateRuntimeRenderRequest() {
  if (!_scene2d)
    return;
  PhSceneRenderRequest request;
  request.width = static_cast<int>(width());
  request.height = static_cast<int>(height());
  request.editorView = true;
  request.enabled = request.width > 0 && request.height > 0;
  setRuntimeRenderRequest(std::move(request));
}

// ---------------------------------------------------------------------------
// Drop item
// ---------------------------------------------------------------------------
void PhScene2dView::dropItem(const QString &descriptor, qreal vpX, qreal vpY) {
  if (!_scene2d)
    return;
  const PhDragItem item = PhDragItem::parse(descriptor);
  if (!item.isValid())
    return;
  auto *instancer = PhEngine::getInstance().getSubsystem<PhAssetInstancer>();
  if (!instancer)
    return;

  const QPointF canvasPos = viewportToCanvas(QPointF(vpX, vpY));
  const PhVector2f position(static_cast<float>(canvasPos.x()),
                            static_cast<float>(canvasPos.y()));
  PhNode2d *node = instancer->instantiate2d(item.toPayload(), &position);
  if (!node)
    return;

  const std::string name = node->getName();
  PhRef<PhNode2d> rootRef(_scene2d->getRootNode());
  auto nodeBox = std::make_shared<std::unique_ptr<PhNode2d>>(
      std::unique_ptr<PhNode2d>(node));
  auto *cs = PhEngine::getInstance().getSubsystem<PhCommandServer>();
  QPointer<PhScene2dView> view(this);
  QPointer<PhSelectionModel> selection(_selection);

  // New nodes go to the top of the scene's children (index 0).
  runSceneTask([view, selection, cs, rootRef, nodeBox, name](PhScene &scene) {
    auto *root = rootRef.get();
    if (!root || !*nodeBox)
      return;
    auto *inserted = nodeBox->get();
    const std::string insertedId = inserted->getId();
    if (cs) {
      cs->execute(std::make_unique<PhInsertNodeCommand<PhNode2d>>(
          root, std::move(*nodeBox), "Add " + name, 0));
    } else {
      root->insertChild(nodeBox->release(), 0);
    }
    if (scene.getSceneState() == PhScene::SceneState::Running)
      inserted->start();
    if (!view)
      return;
    QMetaObject::invokeMethod(
        view,
        [view, selection, insertedId] {
          if (!view)
            return;
          auto *inserted =
              dynamic_cast<PhNode2d *>(PhObjectRegistry::resolve(insertedId));
          if (!inserted)
            return;
          if (selection)
            selection->select(PhSelectionModel::Kind::Node2d, inserted,
                              view->baseScene());
          else
            view->setSelectedNode(inserted);
          view->update();
        },
        Qt::QueuedConnection);
  });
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

void PhScene2dView::PhScene2dViewNode::sync(const QRectF &viewportRect) {
  auto *view = static_cast<PhScene2dView *>(_item);
  auto frame = view ? view->latestRuntimeFrame() : nullptr;
  if (frame && frame->isValid() && frame->frameIndex != _frameIndex) {
    QImage qimg(frame->rgba.data(), frame->width, frame->height,
                frame->width * 4, QImage::Format_RGBA8888);
    delete _qsgTexture;
    _qsgTexture = _window->createTextureFromImage(
        qimg.copy(), QQuickWindow::TextureIsOpaque);
    setTexture(_qsgTexture);
    setFiltering(QSGTexture::Linear);
    _frameIndex = frame->frameIndex;
  } else if (!_qsgTexture && _window) {
    // No engine frame yet: present a 1x1 transparent placeholder so the node is
    // never rendered with a null texture (which fails pipeline creation on the
    // D3D12 RHI backend). Replaced as soon as a real frame arrives.
    QImage placeholder(1, 1, QImage::Format_RGBA8888);
    placeholder.fill(Qt::transparent);
    _qsgTexture = _window->createTextureFromImage(placeholder);
    setTexture(_qsgTexture);
    setFiltering(QSGTexture::Linear);
  }
  setRect(viewportRect);
}

static void registerQmlTypes_PhScene2dView() {
  qmlRegisterType<PhScene2dView>("Phantom", 1, 0, "PhScene2dView");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhScene2dView)

#include "PhScene2dView.moc"
