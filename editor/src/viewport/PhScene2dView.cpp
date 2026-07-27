#include "PhScene2dView.hpp"
#include "PhDragItem.hpp"
#include "PhInputTranslator.hpp"
#include <PhCanvasComponent2d.hpp>
#include <PhCommandServer.hpp>
#include <PhComponentRules.hpp>
#include <PhDropServer.hpp>
#include <PhEngine.hpp>
#include <PhImage.hpp>
#include <PhInsertNodeCommand.hpp>
#include <PhNode2d.hpp>
#include <PhObjectPreset.hpp>
#include <PhReflection.hpp>
#include <PhScene2d.hpp>
#include <PhShapeProvider2d.hpp>
#include <QCoreApplication>
#include <QImage>
#include <QMouseEvent>
#include <QPointer>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QtQuick/private/qsgplaintexture_p.h>

namespace {
PhNode2d *findNode2dById(PhScene *scene, const std::string &id) {
  if (!scene || scene->getSceneType() != PhScene::SceneType::Scene2D ||
      id.empty())
    return nullptr;
  return dynamic_cast<PhNode2d *>(scene->findObjectById(id));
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
  // Reused across frames: the same GPU texture is kept and only its pixels are
  // re-uploaded, avoiding a per-frame texture alloc/free that jitters present.
  QSGPlainTexture *_plainTexture = nullptr;
  uint64_t _frameIndex = 0;
  // Kept alive so the QImage below can wrap its pixels without a deep copy
  // until the next frame replaces it (the GPU upload completes before then).
  std::shared_ptr<const PhSceneRenderFrame> _frame;
};

// ---------------------------------------------------------------------------
// PhScene2dView
// ---------------------------------------------------------------------------
PhScene2dView::PhScene2dView(QQuickItem *parent) : PhSceneView(parent) {}

PhScene2dView::~PhScene2dView() = default;

void PhScene2dView::setSceneId(std::string sceneId) {
  if (_hasScene2d && _canvasController) {
    auto controller = _canvasController;
    runSceneTask([controller](PhScene &scene) {
      if (scene.getSceneType() != PhScene::SceneType::Scene2D)
        return;
      auto &scene2d = static_cast<PhScene2d &>(scene);
      scene2d.getRootNode()->removeComponent(controller.get());
    });
  }

  _hasScene2d = !sceneId.empty();
  if (!_hasScene2d) {
    _selectedObjectId.clear();
    _editComponent.reset();
    setSelectionEditable(false);
    _viewZoom = 1.0f;
    _viewOffset = QPointF(0.0, 0.0);
  }
  PhSceneView::setSceneId(std::move(sceneId));

  if (_hasScene2d) {
    if (!_canvasController)
      _canvasController = std::make_shared<PhCanvasControllerComponent2d>();
    auto controller = _canvasController;
    runSceneTask([controller](PhScene &scene) {
      if (scene.getSceneType() != PhScene::SceneType::Scene2D)
        return;
      auto &scene2d = static_cast<PhScene2d &>(scene);
      scene2d.getRootNode()->addComponent(controller);
    });
    _pendingViewFit = true;
    refreshViewState(false);
  }

  updateRuntimeRenderRequest();
}

void PhScene2dView::clearScene() { setSceneId({}); }

void PhScene2dView::setSelectedNodeId(std::string objectId) {
  if (_selectedObjectId == objectId)
    return;

  detachOverlays(_selectedObjectId);
  // The editor belongs to the node that was selected; the new one resolves its
  // own (or none). Dropping it here keeps nudge/delete from reaching a detached
  // overlay in the window before attachOverlay's callback lands.
  _editComponent.reset();
  _selectedObjectId = std::move(objectId);
  attachOverlay(_selectedObjectId);

  // The selected node shows the gizmo instead of the hover highlight
  if (_hasScene2d) {
    const std::string selectedId = _selectedObjectId;
    runSceneTask([selectedId](PhScene &scene) {
      if (scene.getSceneType() != PhScene::SceneType::Scene2D)
        return;
      auto &scene2d = static_cast<PhScene2d &>(scene);
      auto *hoverNode = scene2d.getHoverNode();
      if (hoverNode && hoverNode->getId() == selectedId)
        scene2d.setHoverNode(nullptr);
    });
  }
  updateRuntimeRenderRequest();
  update();
}

void PhScene2dView::detachOverlays(const std::string &nodeId) {
  if (!_hasScene2d)
    return;
  auto gizmo = _gizmoComponent;
  auto editor = _editComponent;
  runSceneTask([gizmo, editor, nodeId](PhScene &scene) {
    if (scene.getSceneType() != PhScene::SceneType::Scene2D)
      return;
    auto &scene2d = static_cast<PhScene2d &>(scene);
    auto *node = findNode2dById(&scene2d, nodeId);
    for (PhComponent2d *overlay :
         {static_cast<PhComponent2d *>(gizmo.get()),
          static_cast<PhComponent2d *>(editor.get())}) {
      if (!overlay)
        continue;
      scene2d.removePriorityEventHandler(overlay);
      if (node)
        node->removeComponent(overlay);
    }
  });
}

std::string PhScene2dView::editComponentTypeFor(PhScene2d &scene,
                                                const std::string &nodeId) {
  auto *node = findNode2dById(&scene, nodeId);
  if (!node)
    return {};
  // The node holds at most one shape provider, so the editor it names is
  // unambiguous -- that is what makes a single Edit mode possible.
  for (auto *component : node->getAllComponents()) {
    if (!dynamic_cast<PhShapeProvider2d *>(component))
      continue;
    auto editType =
        phEditComponentFor(PhTypeRegistry::getType(&typeid(*component)));
    if (!editType.empty())
      return editType;
  }
  return {};
}

void PhScene2dView::attachOverlay(const std::string &nodeId) {
  if (nodeId.empty() || !_hasScene2d) {
    setSelectionEditable(false);
    return;
  }

  if (_toolMode == Edit) {
    // The editor is chosen by the node, not by the tool: resolve its shape
    // provider's PhMeta::EditComponent and build that. Resolution has to happen
    // on the runtime thread, so the component comes back through the callback.
    QPointer<PhScene2dView> view(this);
    const std::string sceneId = baseSceneId();
    runSceneTask([view, sceneId, nodeId](PhScene &scene) {
      if (scene.getSceneType() != PhScene::SceneType::Scene2D)
        return;
      auto &scene2d = static_cast<PhScene2d &>(scene);
      const std::string editType = editComponentTypeFor(scene2d, nodeId);
      std::shared_ptr<PhShapeEditComponent2d> editor;
      if (!editType.empty())
        editor = std::dynamic_pointer_cast<PhShapeEditComponent2d>(
            phCreateComponentInstance<PhComponent2d>(editType));
      if (editor) {
        if (auto *node = findNode2dById(&scene2d, nodeId))
          node->addComponent(editor);
        scene2d.addPriorityEventHandler(editor.get());
      }
      if (!view)
        return;
      QMetaObject::invokeMethod(
          view,
          [view, sceneId, editor] {
            if (!view || view->baseSceneId() != sceneId)
              return;
            view->_editComponent = editor;
            view->setSelectionEditable(editor != nullptr);
            // Selecting a node with nothing to edit would otherwise leave Edit
            // mode showing no overlay at all -- not even the gizmo. Fall back
            // to Select so the node stays manipulable.
            if (!editor)
              view->setToolMode(Select);
            view->update();
          },
          Qt::QueuedConnection);
    });
    return;
  }

  if (!_gizmoComponent)
    _gizmoComponent = std::make_shared<PhTransformGizmoComponent2d>();
  auto gizmo = _gizmoComponent;
  QPointer<PhScene2dView> view(this);
  const std::string sceneId = baseSceneId();
  runSceneTask([view, sceneId, gizmo, nodeId](PhScene &scene) {
    if (scene.getSceneType() != PhScene::SceneType::Scene2D)
      return;
    auto &scene2d = static_cast<PhScene2d &>(scene);
    if (auto *node = findNode2dById(&scene2d, nodeId))
      node->addComponent(gizmo);
    scene2d.addPriorityEventHandler(gizmo.get());
    // Still report whether Edit would have something to offer, so the UI can
    // enable the toggle while the gizmo is the one attached.
    const bool editable = !editComponentTypeFor(scene2d, nodeId).empty();
    if (!view)
      return;
    QMetaObject::invokeMethod(
        view,
        [view, sceneId, editable] {
          if (view && view->baseSceneId() == sceneId)
            view->setSelectionEditable(editable);
        },
        Qt::QueuedConnection);
  });
}

void PhScene2dView::setSelectionEditable(bool editable) {
  if (_selectionEditable == editable)
    return;
  _selectionEditable = editable;
  emit selectionEditableChanged();
}

void PhScene2dView::setToolMode(ToolMode mode) {
  if (mode == _toolMode)
    return;
  detachOverlays(_selectedObjectId);
  _toolMode = mode;
  _editComponent.reset();
  attachOverlay(_selectedObjectId);
  emit toolModeChanged();
  updateRuntimeRenderRequest();
  update();
}

void PhScene2dView::nudgeEditSelection(int dirX, int dirY, bool fine) {
  auto editor = _editComponent;
  if (_toolMode != Edit || !editor)
    return;
  // World y is up, so a screen-up arrow (+dirY) maps to +world y.
  const float step = fine ? 0.1f : 1.0f;
  const float wx = static_cast<float>(dirX) * step;
  const float wy = static_cast<float>(dirY) * step;
  runSceneTask([editor, wx, wy](PhScene &scene) {
    if (scene.getSceneType() == PhScene::SceneType::Scene2D)
      editor->nudgeSelection(wx, wy);
  });
  update();
}

void PhScene2dView::deleteEditSelection() {
  auto editor = _editComponent;
  if (_toolMode != Edit || !editor)
    return;
  runSceneTask([editor](PhScene &scene) {
    if (scene.getSceneType() == PhScene::SceneType::Scene2D)
      editor->removeSelection();
  });
  update();
}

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
  const std::string objectId =
      (selection.kind == PhSelectionModel::Kind::Node2d &&
       selection.isForSceneId(baseSceneId()))
          ? selection.objectId
          : std::string{};
  setSelectedNodeId(objectId);
}

float PhScene2dView::viewZoom() const { return _viewZoom; }

QPointF PhScene2dView::viewOffset() const { return _viewOffset; }

void PhScene2dView::resetView() {
  const std::string sceneId = baseSceneId();
  QPointer<PhScene2dView> view(this);
  postSceneTask([view, sceneId](PhScene &scene) {
    if (scene.getSceneType() != PhScene::SceneType::Scene2D)
      return;
    auto &scene2d = static_cast<PhScene2d &>(scene);
    scene2d.fitView();
    const float zoom = scene2d.getViewZoom();
    const QPointF offset(scene2d.getViewOffsetX(), scene2d.getViewOffsetY());
    if (view)
      QMetaObject::invokeMethod(
          view,
          [view, sceneId, zoom, offset] {
            if (!view || view->baseSceneId() != sceneId)
              return;
            view->_viewZoom = zoom;
            view->_viewOffset = offset;
            emit view->viewChanged();
            view->update();
          },
          Qt::QueuedConnection);
  });
}

QPointF PhScene2dView::viewportToWorld(const QPointF &vp) const {
  float vpCx = static_cast<float>(width()) * 0.5f;
  float vpCy = static_cast<float>(height()) * 0.5f;
  float z = _viewZoom;
  if (z == 0.0f)
    z = 1.0f;
  const float ox = static_cast<float>(_viewOffset.x());
  const float oy = static_cast<float>(_viewOffset.y());
  float wx = (static_cast<float>(vp.x()) - vpCx - ox) / z;
  float wy = -((static_cast<float>(vp.y()) - vpCy - oy) / z);
  return {static_cast<qreal>(wx), static_cast<qreal>(wy)};
}

// ---------------------------------------------------------------------------
// PhSceneView virtual hooks
// ---------------------------------------------------------------------------
void PhScene2dView::onViewportResized(uint32_t w, uint32_t h) {
  if (!_hasScene2d)
    return;
  const bool fitView = _pendingViewFit && w > 0 && h > 0;
  if (fitView)
    _pendingViewFit = false;

  const std::string sceneId = baseSceneId();
  QPointer<PhScene2dView> view(this);
  postSceneTask([view, sceneId, w, h, fitView](PhScene &scene) {
    if (scene.getSceneType() != PhScene::SceneType::Scene2D)
      return;
    auto &scene2d = static_cast<PhScene2d &>(scene);
    scene2d.dispatchEvent(PhViewportResizeEvent{.width = w, .height = h});
    bool fitted = false;
    if (fitView && scene2d.getViewZoom() == 1.0f &&
        scene2d.getViewOffsetX() == 0.0f && scene2d.getViewOffsetY() == 0.0f) {
      scene2d.fitView();
      fitted = true;
    }
    if (fitted && view)
      QMetaObject::invokeMethod(
          view,
          [view, sceneId] {
            if (view && view->baseSceneId() == sceneId)
              emit view->viewChanged();
          },
          Qt::QueuedConnection);
  });
  refreshViewState(fitView);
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
    if (scene.getSceneType() != PhScene::SceneType::Scene2D)
      return;
    static_cast<PhScene2d &>(scene).setHoverNode(nullptr);
  });
  update();
}

void PhScene2dView::onHoverMoved(float x, float y) {
  if (!_hasScene2d)
    return;

  // Exactly one overlay is attached per mode, so both branches feed the same
  // busy / cursor logic -- Select asks the gizmo, Edit asks whichever shape
  // editor the node resolved to.
  auto gizmo = _toolMode == Select ? _gizmoComponent : nullptr;
  auto editor = _toolMode == Edit ? _editComponent : nullptr;
  const std::string selectedId = _selectedObjectId;
  const std::string sceneId = baseSceneId();
  QPointer<PhScene2dView> view(this);
  postSceneTask([view, gizmo, editor, selectedId, sceneId, x,
                 y](PhScene &scene) {
    if (scene.getSceneType() != PhScene::SceneType::Scene2D)
      return;
    auto &scene2d = static_cast<PhScene2d &>(scene);
    PhNode2d *hit = nullptr;
    const bool overlayBusy = (gizmo && (gizmo->isDragging() ||
                                        gizmo->getHighlightHandle() !=
                                            PhTransformGizmoHandle2d::None)) ||
                             (editor && editor->isDragging());
    if (!overlayBusy)
      hit =
          scene2d.pickNode(scene2d.viewportToWorld(x, y),
                           static_cast<uint32_t>(PhNode2dFlag::NotSelectable));
    if (hit && hit->getId() == selectedId)
      hit = nullptr;
    if (hit != scene2d.getHoverNode())
      scene2d.setHoverNode(hit);

    const PhCursorShape cursor = gizmo    ? gizmo->desiredCursor()
                                 : editor ? editor->desiredCursor()
                                          : PhCursorShape::Default;
    if (view)
      QMetaObject::invokeMethod(
          view,
          [view, sceneId, cursor] {
            if (!view || view->baseSceneId() != sceneId)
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
    const std::string sceneId = baseSceneId();
    QPointer<PhScene2dView> view(this);
    QPointer<PhSelectionModel> selection(_selection);
    postSceneTask([view, selection, sceneId, x = event.x,
                   y = event.y](PhScene &scene) {
      if (scene.getSceneType() != PhScene::SceneType::Scene2D)
        return;
      auto &scene2d = static_cast<PhScene2d &>(scene);
      PhNode2d *hit =
          scene2d.pickNode(scene2d.viewportToWorld(x, y),
                           static_cast<uint32_t>(PhNode2dFlag::NotSelectable));
      const std::string hitId = hit ? hit->getId() : std::string{};
      if (view && selection)
        QMetaObject::invokeMethod(
            view,
            [view, selection, sceneId, hitId] {
              if (!view || view->baseSceneId() != sceneId || !selection)
                return;
              if (!selection->selectObjectId(PhSelectionModel::Kind::Node2d,
                                             hitId, sceneId))
                selection->selectSceneId(sceneId);
            },
            Qt::QueuedConnection);
    });
  }
  refreshViewState(true);
}

void PhScene2dView::onAfterMouseMove() { refreshViewState(true); }
void PhScene2dView::onAfterMouseRelease(const PhMouseButtonEvent &) {
  refreshViewState(true);
}
void PhScene2dView::onAfterWheelScroll() { refreshViewState(true); }

void PhScene2dView::onRuntimeChanged() {
  refreshViewState(false);
  updateRuntimeRenderRequest();
}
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

void PhScene2dView::refreshViewState(bool notify) {
  if (!_hasScene2d)
    return;
  const std::string sceneId = baseSceneId();
  QPointer<PhScene2dView> view(this);
  postSceneTask([view, sceneId, notify](PhScene &scene) {
    if (scene.getSceneType() != PhScene::SceneType::Scene2D)
      return;
    auto &scene2d = static_cast<PhScene2d &>(scene);
    const float zoom = scene2d.getViewZoom();
    const QPointF offset(scene2d.getViewOffsetX(), scene2d.getViewOffsetY());
    if (!view)
      return;
    QMetaObject::invokeMethod(
        view,
        [view, sceneId, notify, zoom, offset] {
          if (!view || view->baseSceneId() != sceneId)
            return;
          const bool changed =
              view->_viewZoom != zoom || view->_viewOffset != offset;
          view->_viewZoom = zoom;
          view->_viewOffset = offset;
          if (notify || changed)
            emit view->viewChanged();
        },
        Qt::QueuedConnection);
  });
}

void PhScene2dView::updateRuntimeRenderRequest() {
  if (!_hasScene2d)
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
  if (!_hasScene2d)
    return;
  const PhDragItem item = PhDragItem::parse(descriptor);
  if (!item.isValid())
    return;
  auto *drops = PhEngine::getInstance().getSubsystem<PhDropServer>();
  if (!drops)
    return;

  const QPointF worldPos = viewportToWorld(QPointF(vpX, vpY));
  auto outcome = drops->resolve(PhDropTarget::Scene2d, item.toPayload());
  PhNode2d *node = outcome.node2d.release();
  if (!node)
    return;

  const std::string name = node->getName();
  auto nodeBox = std::make_shared<std::unique_ptr<PhNode2d>>(
      std::unique_ptr<PhNode2d>(node));
  auto *cs = PhEngine::getInstance().getSubsystem<PhCommandServer>();
  const std::string sceneId = baseSceneId();
  const PhVector2f world(static_cast<float>(worldPos.x()),
                         static_cast<float>(worldPos.y()));
  QPointer<PhScene2dView> view(this);
  QPointer<PhSelectionModel> selection(_selection);

  // New nodes go to the top of the target's children (index 0). A canvas drops
  // at the scene root; other content drops into the canvas under the cursor
  // (else the first canvas), positioned in that canvas's local frame.
  runSceneTask([view, selection, cs, nodeBox, sceneId, name,
                world](PhScene &scene) {
    if (scene.getSceneType() != PhScene::SceneType::Scene2D)
      return;
    auto &scene2d = static_cast<PhScene2d &>(scene);
    auto *root = scene2d.getRootNode();
    if (!root || !*nodeBox)
      return;
    auto *inserted = nodeBox->get();
    const std::string insertedId = inserted->getId();

    PhNode2d *parent = root;
    if (!inserted->getComponent<PhCanvasComponent2d>()) {
      const auto canvases = scene2d.getCanvases();
      for (auto *c : canvases)
        if (c->containsPoint(world)) {
          parent = c;
          break;
        }
      if (parent == root && !canvases.empty())
        parent = canvases.front();
    }

    PhVector2f localPos = world;
    if (parent != root) {
      const PhMatrix4f inv = parent->getWorldMatrix().inverse();
      localPos = {inv(0, 0) * world.x() + inv(0, 1) * world.y() + inv(0, 3),
                  inv(1, 0) * world.x() + inv(1, 1) * world.y() + inv(1, 3)};
    }
    inserted->setPosition(localPos);

    if (cs) {
      cs->execute(std::make_unique<PhInsertNodeCommand<PhNode2d>>(
          parent, std::move(*nodeBox), "Add " + name, 0));
    } else {
      parent->insertChild(nodeBox->release(), 0);
    }
    if (scene.getSceneState() == PhScene::SceneState::Running)
      inserted->start();
    if (!view)
      return;
    QMetaObject::invokeMethod(
        view,
        [view, selection, sceneId, insertedId] {
          if (!view || view->baseSceneId() != sceneId)
            return;
          if (selection)
            selection->selectObjectId(PhSelectionModel::Kind::Node2d,
                                      insertedId, sceneId);
          else
            view->setSelectedNodeId(insertedId);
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

PhScene2dView::PhScene2dViewNode::~PhScene2dViewNode() { delete _plainTexture; }

QSGTexture *PhScene2dView::PhScene2dViewNode::texture() const {
  return QSGSimpleTextureNode::texture();
}

void PhScene2dView::PhScene2dViewNode::sync(const QRectF &viewportRect) {
  auto *view = static_cast<PhScene2dView *>(_item);
  auto frame = view ? view->latestRuntimeFrame() : nullptr;
  if (frame && frame->isValid() && frame->frameIndex != _frameIndex) {
    // Retain the frame so the QImage can reference its pixels without a deep
    // copy; the texture's upload completes before _frame is replaced next sync.
    _frame = frame;
    QImage qimg(_frame->rgba.data(), _frame->width, _frame->height,
                _frame->width * 4, QImage::Format_RGBA8888);
    if (!_plainTexture) {
      _plainTexture = new QSGPlainTexture();
      setTexture(_plainTexture);
      setFiltering(QSGTexture::Linear);
    }
    // Re-upload into the existing GPU texture (recreated only if the size
    // changes), instead of allocating a fresh texture every frame.
    _plainTexture->setHasAlphaChannel(false);
    _plainTexture->setImage(qimg);
    markDirty(QSGNode::DirtyMaterial);
    _frameIndex = frame->frameIndex;
  } else if (!_plainTexture) {
    // No engine frame yet: present a 1x1 transparent placeholder so the node is
    // never rendered with a null texture (which fails pipeline creation on the
    // D3D12 RHI backend). Replaced as soon as a real frame arrives.
    QImage placeholder(1, 1, QImage::Format_RGBA8888);
    placeholder.fill(Qt::transparent);
    _plainTexture = new QSGPlainTexture();
    _plainTexture->setImage(placeholder);
    setTexture(_plainTexture);
    setFiltering(QSGTexture::Linear);
  }
  setRect(viewportRect);
}

static void registerQmlTypes_PhScene2dView() {
  qmlRegisterType<PhScene2dView>("Phantom", 1, 0, "PhScene2dView");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhScene2dView)

#include "PhScene2dView.moc"
