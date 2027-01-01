#include "viewport/PhScene2dView.hpp"

#include "PhEditor.hpp"
#include "common/PhDragItem.hpp"
#include <PhEngine.hpp>
#include <command/PhCommandServer.hpp>
#include <command/node/PhInsertNodeCommand.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/PhDropServer.hpp>
#include <scene/PhObjectPreset.hpp>
#include <scene/PhSceneEdits.hpp>

#include <QCoreApplication>
#include <QPointer>
#include <QQmlEngine>
#include <utility>

namespace {
// The later items of a set dropped at once step down-right from the cursor,
// so they do not land in one stack.
constexpr qreal kDropStepPx = 24.0;

PhScene2d *scene2d(PhScene &scene) { return dynamic_cast<PhScene2d *>(&scene); }

const uint32_t kNotSelectable =
    static_cast<uint32_t>(PhNodeFlag::NotSelectable);
} // namespace

PhScene2dView::PhScene2dView(QQuickItem *parent) : PhSceneView(parent) {}

PhScene2dView::~PhScene2dView() = default;

void PhScene2dView::setSceneId(std::string sceneId) {
  if (_hasScene && _controller) {
    auto controller = _controller;
    runSceneTask([controller](PhScene &scene) {
      if (auto *s = scene2d(scene))
        s->rootNode()->removeComponent(controller.get());
    });
  }
  setActiveNode({});
  _hasScene = !sceneId.empty();
  _selectedIds.clear();
  PhSceneView::setSceneId(std::move(sceneId));
  if (_hasScene) {
    if (!_controller)
      _controller = std::make_shared<PhViewControllerComponent2d>();
    auto controller = _controller;
    runSceneTask([controller](PhScene &scene) {
      if (auto *s = scene2d(scene))
        s->rootNode()->addComponent(controller);
    });
    _pendingViewFit = true;
    refreshViewState(false);
  }
  // A view laid out before it was given the scene saw its resize go by.
  if (_hasScene && width() > 0 && height() > 0)
    onViewportResized(static_cast<uint32_t>(width()),
                      static_cast<uint32_t>(height()));
  else
    updateRuntimeRenderRequest();
}

void PhScene2dView::clearScene() { setSceneId({}); }

void PhScene2dView::setActiveNode(std::string objectId) {
  if (_activeId == objectId)
    return;
  if (!_gizmo && !objectId.empty() && _hasScene)
    _gizmo = std::make_shared<PhTransformGizmoComponent2d>();
  // The gizmo goes with the active node: off the old one, onto the new.
  if (_hasScene && _gizmo)
    runSceneTask(
        [gizmo = _gizmo, to = objectId, ids = _selectedIds,
         mode = static_cast<PhTransformGizmoMode>(_gizmoMode)](PhScene &scene) {
          // Off the node itself, which an undo may have taken out of the scene.
          if (auto *node = gizmo->ownerNode())
            node->removeComponent(gizmo.get());
          gizmo->setSelection(ids);
          gizmo->setMode(mode);
          if (auto *node = dynamic_cast<PhNode2d *>(scene.findObjectById(to)))
            node->addComponent(gizmo);
        });
  _activeId = std::move(objectId);
}

void PhScene2dView::setGizmoMode(int mode) {
  if (_gizmoMode == mode)
    return;
  _gizmoMode = mode;
  if (auto gizmo = _gizmo; gizmo && hasScene())
    postSceneTask([gizmo, m = static_cast<PhTransformGizmoMode>(mode)](
                      PhScene &) { gizmo->setMode(m); });
  emit gizmoModeChanged();
  updateRuntimeRenderRequest();
  update();
}

void PhScene2dView::onHoverMoved(float, float) {
  auto gizmo = _gizmo;
  if (!gizmo)
    return;
  const std::string sceneId = baseSceneId();
  QPointer<PhScene2dView> view(this);
  askScene([view, gizmo, sceneId](PhScene &) {
    const PhCursorShape cursor = gizmo->desiredCursor();
    if (view)
      QMetaObject::invokeMethod(
          view,
          [view, sceneId, cursor] {
            if (view && view->baseSceneId() == sceneId)
              view->setCursor(toQtCursor(cursor));
          },
          Qt::QueuedConnection);
  });
}

std::function<size_t()> PhScene2dView::pointerFeedback() const {
  return [gizmo = _gizmo] {
    return gizmo ? static_cast<size_t>(gizmo->highlightedHandle()) : 0;
  };
}

void PhScene2dView::reflectSelection(
    const PhSelectionModel::Selection &selection) {
  const bool ours = selection.kind == PhSelectionModel::Kind::Node &&
                    selection.isForSceneId(baseSceneId());
  _selectedIds = ours ? selection.objectIds() : std::vector<std::string>{};
  setActiveNode(ours ? selection.activeId() : std::string{});
  if (_gizmo && hasScene())
    runSceneTask([gizmo = _gizmo, ids = _selectedIds](PhScene &) {
      gizmo->setSelection(ids);
    });
  updateRuntimeRenderRequest();
  update();
}

PhVector2f PhScene2dView::viewportToWorld(const QPointF &at) const {
  const float scale = _viewScale > 0.0f ? _viewScale : 1.0f;
  return {
      static_cast<float>(_viewCenter.x() + (at.x() - width() * 0.5) / scale),
      static_cast<float>(_viewCenter.y() - (at.y() - height() * 0.5) / scale)};
}

void PhScene2dView::resetView() {
  QPointer<PhScene2dView> view(this);
  postSceneTask([view](PhScene &scene) {
    if (auto *s = scene2d(scene))
      s->fitView();
  });
  refreshViewState(true);
}

void PhScene2dView::refreshViewState(bool notify) {
  if (!_hasScene)
    return;
  const std::string sceneId = baseSceneId();
  QPointer<PhScene2dView> view(this);
  askScene([view, sceneId, notify](PhScene &scene) {
    auto *s = scene2d(scene);
    if (!s || !view)
      return;
    const float scale = s->viewScale();
    const PhVector2f c = s->viewCenter();
    const bool isFitted = s->isViewFitted();
    const PhVector2f f = s->fittedSize();
    QMetaObject::invokeMethod(
        view,
        [view, sceneId, notify, scale, c, isFitted, f] {
          if (!view || view->baseSceneId() != sceneId)
            return;
          const QPointF center(c.x(), c.y());
          const bool changed = view->_viewScale != scale ||
                               view->_viewCenter != center ||
                               view->_isViewFitted != isFitted;
          view->_isViewFitted = isFitted;
          view->_fittedSize = QSizeF(f.x(), f.y());
          view->_viewScale = scale;
          view->_viewCenter = center;
          if (notify || changed)
            emit view->viewChanged();
        },
        Qt::QueuedConnection);
  });
}

void PhScene2dView::updateRuntimeRenderRequest() {
  if (!_hasScene)
    return;
  PhSceneRenderRequest request;
  askForScreenPixels(request);
  request.selectedObjectIds = _selectedIds;
  request.editorView = true;
  request.clearColor = clearColor();
  setRuntimeRenderRequest(std::move(request));
}

void PhScene2dView::onViewportResized(uint32_t w, uint32_t h) {
  if (!_hasScene)
    return;
  const bool fit = _pendingViewFit && w > 0 && h > 0;
  if (fit)
    _pendingViewFit = false;
  postSceneTask([w, h, fit](PhScene &scene) {
    auto *s = scene2d(scene);
    if (!s)
      return;
    s->dispatchEvent(PhViewportResizeEvent{.width = w, .height = h});
    // Only a view nobody has moved: a restored view stays where it was.
    if (fit && s->viewCenter() == PhVector2f(0.0f, 0.0f) &&
        s->viewScale() == PhScene2d::kDefaultViewScale)
      s->fitView();
  });
  refreshViewState(fit);
  updateRuntimeRenderRequest();
}

void PhScene2dView::onAfterMousePress(const PhMouseButtonEvent &event,
                                      bool consumed) {
  _clickPending = false;
  if (event.button != PhMouseButtonEvent::Button::Left || !_selection ||
      (event.modifiers & (PhModShift | PhModAlt)))
    return;
  const std::string sceneId = baseSceneId();
  const QPointF pressPos(event.x, event.y);
  const bool toggle = (event.modifiers & PhModCtrl) != 0;
  QPointer<PhScene2dView> view(this);
  postSceneTask([view, sceneId, pressPos, toggle, consumed,
                 gizmo = _gizmo](PhScene &scene) {
    auto *s = scene2d(scene);
    if (!s || !view)
      return;
    // The gizmo took the press: a drag moves the selection, and only a
    // press on a body (or the centre over one) that does not drag picks out
    // the one clicked.
    if (consumed &&
        (!gizmo ||
         (gizmo->pressedHandle() != PhTransformGizmo2dHandle::Body &&
          gizmo->pressedHandle() != PhTransformGizmo2dHandle::Center)))
      return;
    PhNode2d *hit =
        s->pickNode(s->viewportToWorld(static_cast<float>(pressPos.x()),
                                       static_cast<float>(pressPos.y())),
                    kNotSelectable);
    QMetaObject::invokeMethod(
        view,
        [view, sceneId, pressPos, toggle, consumed,
         hitId = hit ? hit->id() : std::string{}] {
          if (!view || view->baseSceneId() != sceneId)
            return;
          if (consumed)
            view->deferClick(pressPos, hitId, false);
          else
            view->pressSelect(pressPos, toggle, hitId);
        },
        Qt::QueuedConnection);
  });
}

void PhScene2dView::pressSelect(const QPointF &pressPos, bool toggle,
                                const std::string &hitId) {
  const std::string sceneId = baseSceneId();
  const auto &current = _selection->current();
  const bool selected = current.kind == PhSelectionModel::Kind::Node &&
                        current.isForSceneId(sceneId) &&
                        current.contains(hitId);
  if (hitId.empty()) {
    // Empty space: a drag is a marquee, a click selects the scene.
    armMarquee(pressPos);
    deferClick(pressPos, hitId, toggle);
  } else if (toggle) {
    _selection->pick(PhSelectionModel::Kind::Node, sceneId,
                     std::span(&hitId, 1), PhSelectOp::Toggle);
  } else if (!selected) {
    _selection->pick(PhSelectionModel::Kind::Node, sceneId,
                     std::span(&hitId, 1), PhSelectOp::Replace);
  }
}

void PhScene2dView::deferClick(const QPointF &pressPos,
                               const std::string &hitId, bool toggle) {
  _clickPending = true;
  _clickPos = pressPos;
  _clickId = hitId;
  _clickToggle = toggle;
  // A quick click can be over before the pick came back from the scene.
  if (!isLeftButtonDown())
    finishClick(pressPos);
}

void PhScene2dView::finishClick(const QPointF &releasePos) {
  if (!_clickPending || !_selection)
    return;
  _clickPending = false;
  const QPointF travel = releasePos - _clickPos;
  if (qAbs(travel.x()) + qAbs(travel.y()) > kClickTravel)
    return;
  std::vector<std::string> ids;
  if (!_clickId.empty())
    ids.push_back(_clickId);
  _selection->pick(PhSelectionModel::Kind::Node, baseSceneId(), ids,
                   _clickToggle ? PhSelectOp::Toggle : PhSelectOp::Replace);
}

void PhScene2dView::onAfterMouseMove() { refreshViewState(false); }

void PhScene2dView::onAfterMouseRelease(const PhMouseButtonEvent &event) {
  if (event.button == PhMouseButtonEvent::Button::Left)
    finishClick(QPointF(event.x, event.y));
  refreshViewState(false);
}

void PhScene2dView::onMarqueeFinished(const QRectF &rect, uint32_t modifiers) {
  _clickPending = false;
  if (!_hasScene || !_selection)
    return;
  const std::string sceneId = baseSceneId();
  const bool add = (modifiers & PhModCtrl) != 0;
  QPointer<PhScene2dView> view(this);
  QPointer<PhSelectionModel> selection(_selection);
  postSceneTask([view, selection, sceneId, rect, add](PhScene &scene) {
    auto *s = scene2d(scene);
    if (!s)
      return;
    std::vector<std::string> hitIds;
    for (auto *node : s->pickNodesInRect(
             s->viewportToWorld(static_cast<float>(rect.left()),
                                static_cast<float>(rect.top())),
             s->viewportToWorld(static_cast<float>(rect.right()),
                                static_cast<float>(rect.bottom())),
             kNotSelectable))
      hitIds.push_back(node->id());
    if (view && selection)
      QMetaObject::invokeMethod(
          view,
          [view, selection, sceneId, hitIds, add] {
            if (!view || view->baseSceneId() != sceneId || !selection)
              return;
            selection->pick(PhSelectionModel::Kind::Node, sceneId, hitIds,
                            add ? PhSelectOp::Add : PhSelectOp::Replace);
          },
          Qt::QueuedConnection);
  });
}

void PhScene2dView::onAfterWheelScroll() { refreshViewState(true); }

void PhScene2dView::onNavDragBegin() {
  if (auto controller = _controller)
    postSceneTask([controller](PhScene &) { controller->beginGesture(); });
}

void PhScene2dView::onNavDrag(NavTool tool, float dx, float dy) {
  auto controller = _controller;
  if (!controller)
    return;
  postSceneTask([controller, tool, dx, dy](PhScene &) {
    if (tool == Pan)
      controller->panBy(dx, dy);
    else
      controller->zoomBy(dy);
  });
  refreshViewState(true);
}

void PhScene2dView::onRuntimeChanged() {
  refreshViewState(false);
  updateRuntimeRenderRequest();
}

QSGNode *PhScene2dView::doUpdatePaintNode(QSGNode *oldNode) {
  QSGNode *root = oldNode;
  if (!root) {
    root = new QSGNode();
    auto *sceneNode = new PhSceneFrameNode(this);
    root->appendChildNode(sceneNode);
    _sceneNode = sceneNode;
  }
  showPicture(*_sceneNode);
  return root;
}

void PhScene2dView::dropItem(const QString &descriptor, qreal vpX, qreal vpY) {
  if (!_hasScene)
    return;
  auto &drops = PhEditor::engine().getSubsystem<PhDropServer>();
  auto made = std::make_shared<std::vector<std::unique_ptr<PhNode2d>>>();
  for (const PhDragItem &item : PhDragItem::parseAll(descriptor))
    if (auto outcome = drops.resolve(PhDropTarget::Scene2d, item.toPayload());
        outcome.node)
      if (auto *node = dynamic_cast<PhNode2d *>(outcome.node.get())) {
        outcome.node.release();
        made->push_back(std::unique_ptr<PhNode2d>(node));
      }
  if (!made->empty())
    insertAt(std::move(made), QPointF(vpX, vpY));
}

void PhScene2dView::addObjectAt(const QString &presetId, const QPointF &at,
                                const std::string &parentId) {
  if (!_hasScene)
    return;
  auto node = presetId.isEmpty()
                  ? std::make_unique<PhNode2d>("Node")
                  : phMakePresetNode<PhNode2d>(presetId.toStdString());
  if (!node)
    return;
  auto made = std::make_shared<std::vector<std::unique_ptr<PhNode2d>>>();
  made->push_back(std::move(node));
  insertAt(std::move(made), at, parentId);
}

void PhScene2dView::insertAt(
    std::shared_ptr<std::vector<std::unique_ptr<PhNode2d>>> made,
    const QPointF &at, std::string parentId) {
  std::vector<PhVector2f> points;
  for (size_t i = 0; i < made->size(); ++i) {
    const qreal step = kDropStepPx * static_cast<qreal>(i);
    points.push_back(viewportToWorld(at + QPointF(step, step)));
  }
  auto *cs = PhEditor::engine().findSubsystem<PhCommandServer>();
  const std::string sceneId = baseSceneId();
  QPointer<PhScene2dView> view(this);
  QPointer<PhSelectionModel> selection(_selection);
  auto insertedIds = std::make_shared<std::vector<std::string>>();
  runSceneTask(
      [cs, made, points, parentId, insertedIds](PhScene &scene) {
        auto *s = scene2d(scene);
        if (!s)
          return;
        PhCommandGroupScope group(cs, made->size(), "Add Items");
        for (size_t i = 0; i < made->size(); ++i) {
          auto &node = (*made)[i];
          if (!node)
            continue;
          auto *parent = dynamic_cast<PhNode2d *>(s->findObjectById(parentId));
          if (!parent)
            parent = s->rootNode();
          PhNode2d *inserted = node.get();
          inserted->setPosition(parent->worldToLocal(points[i]));
          inserted->setName(phUniqueChildName(parent, inserted->name()));
          insertedIds->push_back(inserted->id());
          const std::string label = "Add " + inserted->name();
          if (cs)
            cs->execute(std::make_unique<PhInsertNodeCommand>(
                parent, std::move(node), label));
          else
            parent->addChild(std::move(node));
        }
      },
      // After the publish: the outliner and the panel read the directory.
      [view, selection, sceneId, insertedIds] {
        if (!view || view->baseSceneId() != sceneId || insertedIds->empty())
          return;
        if (selection)
          selection->pick(PhSelectionModel::Kind::Node, sceneId, *insertedIds,
                          PhSelectOp::Replace);
        view->update();
      });
}

void PhScene2dView::pickForContextMenu(const QPointF &at) {
  const std::string sceneId = baseSceneId();
  QPointer<PhScene2dView> view(this);
  postSceneTask([view, sceneId, at](PhScene &scene) {
    ContextTarget target;
    if (auto *s = scene2d(scene))
      if (PhNode2d *hit =
              s->pickNode(s->viewportToWorld(static_cast<float>(at.x()),
                                             static_cast<float>(at.y())),
                          kNotSelectable))
        target = {hit->id(), hit->name()};
    if (view)
      QMetaObject::invokeMethod(
          view,
          [view, sceneId, at, target] {
            if (view && view->baseSceneId() == sceneId)
              view->showContextMenu(at, target);
          },
          Qt::QueuedConnection);
  });
}

static void registerQmlTypes_PhScene2dView() {
  qmlRegisterType<PhScene2dView>("Phantom", 1, 0, "PhScene2dView");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhScene2dView)
