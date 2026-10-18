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
#include <PhSceneEdits.hpp>
#include <PhSceneObjectDirectory.hpp>
#include <PhShapeProvider2d.hpp>
#include <PhTextureCrop2d.hpp>
#include <QCoreApplication>
#include <QImage>
#include <QMouseEvent>
#include <QPointer>
#include <QQmlEngine>
#include <QQuickWindow>
#include <utility>

namespace {
PhNode2d *findNode2dById(PhScene *scene, const std::string &id) {
  if (!scene || scene->getSceneType() != PhScene::SceneType::Scene2D ||
      id.empty())
    return nullptr;
  return dynamic_cast<PhNode2d *>(scene->findObjectById(id));
}

// The later items of a set dropped at once step down-right from the cursor,
// so they do not land in one stack.
constexpr qreal kDropStepPx = 24.0;

// The drop preview: drawn by the editor's view and never into a canvas, so no
// output shows it (EditorOnly, see phCollectEditorOnlyDrawNodes2d); kept out
// of the outliner, the file and the modified check, and never picked.
constexpr const char *kDropPreviewName = "DropPreview";
constexpr uint32_t kDropPreviewFlags =
    static_cast<uint32_t>(PhNode2dFlag::EditorOnly) |
    static_cast<uint32_t>(PhNode2dFlag::HiddenInHierarchy) |
    static_cast<uint32_t>(PhNode2dFlag::NotSerializable) |
    static_cast<uint32_t>(PhNode2dFlag::NotSelectable);

// What a node dropped at world point `w` goes under: a canvas at the scene
// root; other content into the canvas in front under the point (the last one
// drawn), else the first canvas, so it is rendered.
PhNode2d *dropParent(PhScene2d &scene, const PhNode2d &node,
                     const PhVector2f &w) {
  PhNode2d *root = scene.getRootNode();
  if (node.getComponent<PhCanvasComponent2d>())
    return root;
  const auto canvases = scene.getCanvases();
  for (auto c = canvases.rbegin(); c != canvases.rend(); ++c)
    if ((*c)->containsPoint(w))
      return *c;
  return canvases.empty() ? root : canvases.front();
}

// Put `node` at world point `w` in the frame of `parent` (which it need not be
// in yet).
void placeUnder(PhNode2d &node, const PhNode2d &parent, const PhVector2f &w) {
  const PhMatrix4f inv = parent.getWorldMatrix().inverse();
  node.setPosition({inv(0, 0) * w.x() + inv(0, 1) * w.y() + inv(0, 3),
                    inv(1, 0) * w.x() + inv(1, 1) * w.y() + inv(1, 3)});
}

void deleteNode(PhNode2d *node) {
  if (!node)
    return;
  if (auto *parent = node->getParent())
    parent->removeChild(node);
  delete node;
}
} // namespace

// ---------------------------------------------------------------------------
// PhScene2dView
// ---------------------------------------------------------------------------
PhScene2dView::PhScene2dView(QQuickItem *parent) : PhSceneView(parent) {}

PhScene2dView::~PhScene2dView() = default;

void PhScene2dView::setSceneId(std::string sceneId) {
  // Taken out of the scene it is in, before the view leaves it.
  if (baseSceneId() != sceneId)
    endDropPreview();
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
    _selectedObjectIds.clear();
    _selectedObjectId.clear();
    _editComponent.reset();
    setSelectionEditable(false);
    setSelectionCroppable(false);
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
    pushSnapEnabled();
  }

  // A view laid out before it was given the scene saw its resize go by
  // unheeded (onViewportResized waits for a scene), so the scene still has the
  // size it last had -- 800x600 when new. Overlays sized by it, such as the
  // gizmo's scissors, then fell outside a smaller render target.
  if (_hasScene2d && width() > 0 && height() > 0)
    onViewportResized(static_cast<uint32_t>(width()),
                      static_cast<uint32_t>(height()));
  else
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
  auto crop = _cropComponent;
  runSceneTask([gizmo, editor, crop, nodeId](PhScene &scene) {
    if (scene.getSceneType() != PhScene::SceneType::Scene2D)
      return;
    auto &scene2d = static_cast<PhScene2d &>(scene);
    auto *node = findNode2dById(&scene2d, nodeId);
    for (PhComponent2d *overlay :
         {static_cast<PhComponent2d *>(gizmo.get()),
          static_cast<PhComponent2d *>(editor.get()),
          static_cast<PhComponent2d *>(crop.get())}) {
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
    auto editType = phEditComponentFor(component->getTypeInfo());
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
          [view, sceneId, nodeId, editor] {
            if (!view || view->baseSceneId() != sceneId ||
                view->_selectedObjectId != nodeId || view->_toolMode != Edit)
              return;
            view->_editComponent = editor;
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

  if (_toolMode == Crop) {
    if (!_cropComponent)
      _cropComponent = std::make_shared<PhCropEditComponent2d>();
    QPointer<PhScene2dView> view(this);
    const std::string sceneId = baseSceneId();
    runSceneTask([view, sceneId, nodeId, crop = _cropComponent](PhScene &scene) {
      if (scene.getSceneType() != PhScene::SceneType::Scene2D)
        return;
      auto &scene2d = static_cast<PhScene2d &>(scene);
      auto *node = findNode2dById(&scene2d, nodeId);
      if (node) {
        node->addComponent(crop);
        scene2d.addPriorityEventHandler(crop.get());
      }
      const bool cropping = node && crop->hasTarget();
      if (cropping || !view)
        return;
      // Selected something with no picture to crop (from the outliner, say):
      // back to Select, as Edit does, rather than an overlay with nothing on.
      QMetaObject::invokeMethod(
          view,
          [view, sceneId, nodeId] {
            if (view && view->baseSceneId() == sceneId &&
                view->_selectedObjectId == nodeId && view->_toolMode == Crop)
              view->setToolMode(Select);
          },
          Qt::QueuedConnection);
    });
    return;
  }

  if (!_gizmoComponent)
    _gizmoComponent = std::make_shared<PhTransformGizmoComponent2d>();
  auto gizmo = _gizmoComponent;
  runSceneTask([gizmo, nodeId](PhScene &scene) {
    if (scene.getSceneType() != PhScene::SceneType::Scene2D)
      return;
    auto &scene2d = static_cast<PhScene2d &>(scene);
    if (auto *node = findNode2dById(&scene2d, nodeId))
      node->addComponent(gizmo);
    scene2d.addPriorityEventHandler(gizmo.get());
  });
}

void PhScene2dView::setSelectionEditable(bool editable) {
  if (_selectionEditable == editable)
    return;
  _selectionEditable = editable;
  emit selectionEditableChanged();
}

void PhScene2dView::setSelectionCroppable(bool croppable) {
  if (_selectionCroppable == croppable)
    return;
  _selectionCroppable = croppable;
  emit selectionCroppableChanged();
}

void PhScene2dView::setSnapEnabled(bool enabled) {
  if (_snapEnabled == enabled)
    return;
  _snapEnabled = enabled;
  pushSnapEnabled();
  emit snapEnabledChanged();
}

void PhScene2dView::pushSnapEnabled() {
  if (!_hasScene2d)
    return;
  const bool enabled = _snapEnabled;
  runSceneTask([enabled](PhScene &scene) {
    if (scene.getSceneType() == PhScene::SceneType::Scene2D)
      static_cast<PhScene2d &>(scene).setSnapEnabled(enabled);
  });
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

void PhScene2dView::selectAllEditPoints() {
  if (!_editComponent)
    return;
  runSceneTask([editor = _editComponent](PhScene &) {
    constexpr float kEverywhere = 1e9f;
    editor->selectPointsInRect({-kEverywhere, -kEverywhere},
                               {kEverywhere, kEverywhere}, false);
  });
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

void PhScene2dView::reflectSelection(
    const PhSelectionModel::Selection &selection) {
  const bool ours = selection.kind == PhSelectionModel::Kind::Node2d &&
                    selection.isForSceneId(baseSceneId());
  _selectedObjectIds =
      ours ? selection.objectIds() : std::vector<std::string>{};
  setSelectedNodeId(ours ? selection.activeId() : std::string{});
  // The gizmo sits on the active node and carries the rest along.
  if (_gizmoComponent && hasScene())
    runSceneTask([gizmo = _gizmoComponent, ids = _selectedObjectIds](
                     PhScene &) { gizmo->setSelection(ids); });
  updateRuntimeRenderRequest();
  update();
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
}

void PhScene2dView::onHoverMoved(float x, float y) {
  if (!_hasScene2d)
    return;

  // Exactly one overlay is attached per mode, so every branch feeds the same
  // busy / cursor logic -- Select asks the gizmo, Edit asks whichever shape
  // editor the node resolved to, Crop the crop tool (a shape editor too, as
  // far as this goes).
  auto gizmo = _toolMode == Select ? _gizmoComponent : nullptr;
  std::shared_ptr<PhShapeEditComponent2d> editor;
  if (_toolMode == Edit)
    editor = _editComponent;
  else if (_toolMode == Crop)
    editor = _cropComponent;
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
            // The cursor only: the hover highlight comes with the next frame.
            view->setCursor(toQtCursor(cursor));
          },
          Qt::QueuedConnection);
  });
}

void PhScene2dView::onAfterMousePress(const PhMouseButtonEvent &event,
                                      bool consumed) {
  _clickPending = false;
  // A press the crop tool did not take is off the picture: cropping is done,
  // and the press goes on to do what it does in Select -- picking what it hit.
  if (!consumed && _toolMode == Crop &&
      event.button == PhMouseButtonEvent::Button::Left)
    setToolMode(Select);
  // The gizmo took a press on the body of the selection: a drag moves all of
  // it, a click without one picks out the node clicked.
  if (consumed && event.button == PhMouseButtonEvent::Button::Left &&
      !(event.modifiers & (PhModShift | PhModAlt | PhModCtrl)) &&
      _toolMode == Select && _gizmoComponent && _selection) {
    const std::string sceneId = baseSceneId();
    const QPointF pressPos(event.x, event.y);
    QPointer<PhScene2dView> view(this);
    postSceneTask(
        [view, gizmo = _gizmoComponent, sceneId, pressPos](PhScene &scene) {
          if (scene.getSceneType() != PhScene::SceneType::Scene2D ||
              !gizmo->pressedBody())
            return;
          auto &scene2d = static_cast<PhScene2d &>(scene);
          PhNode2d *hit = scene2d.pickNode(
              scene2d.viewportToWorld(static_cast<float>(pressPos.x()),
                                      static_cast<float>(pressPos.y())),
              static_cast<uint32_t>(PhNode2dFlag::NotSelectable));
          if (!hit || !view)
            return;
          QMetaObject::invokeMethod(
              view,
              [view, sceneId, pressPos, hitId = hit->getId()] {
                if (view && view->baseSceneId() == sceneId)
                  view->deferClick(pressPos, hitId, false);
              },
              Qt::QueuedConnection);
        });
  }
  // Shift/Alt+Left pans the view; don't let it change the selection
  if (!consumed && event.button == PhMouseButtonEvent::Button::Left &&
      !(event.modifiers & (PhModShift | PhModAlt)) && _selection) {
    const std::string sceneId = baseSceneId();
    const bool toggle = (event.modifiers & PhModCtrl) != 0;
    const QPointF pressPos(event.x, event.y);
    QPointer<PhScene2dView> view(this);
    QPointer<PhSelectionModel> selection(_selection);
    postSceneTask([view, selection, sceneId, pressPos, toggle](PhScene &scene) {
      if (scene.getSceneType() != PhScene::SceneType::Scene2D)
        return;
      auto &scene2d = static_cast<PhScene2d &>(scene);
      PhNode2d *hit = scene2d.pickNode(
          scene2d.viewportToWorld(static_cast<float>(pressPos.x()),
                                  static_cast<float>(pressPos.y())),
          static_cast<uint32_t>(PhNode2dFlag::NotSelectable));
      const std::string hitId = hit ? hit->getId() : std::string{};
      const bool canvas = hit && hit->getComponent<PhCanvasComponent2d>();
      if (view && selection)
        QMetaObject::invokeMethod(
            view,
            [view, selection, sceneId, pressPos, toggle, hitId, canvas] {
              if (!view || view->baseSceneId() != sceneId || !selection)
                return;
              view->pressSelect(pressPos, toggle, hitId, canvas);
            },
            Qt::QueuedConnection);
    });
  }
  refreshViewState(true);
}

void PhScene2dView::pressSelect(const QPointF &pressPos, bool toggle,
                                const std::string &hitId, bool canvas) {
  const std::string sceneId = baseSceneId();
  // Edit mode: a drag picks the shape's points, which the editor holds; only
  // a click without Ctrl (that one is the points') changes which node it is.
  if (_toolMode == Edit && _editComponent) {
    armMarquee(pressPos);
    if (!toggle)
      deferClick(pressPos, hitId, false);
    return;
  }
  const auto &current = _selection->current();
  const bool selected = current.kind == PhSelectionModel::Kind::Node2d &&
                        current.isForSceneId(sceneId) &&
                        current.contains(hitId);
  // Empty space or a canvas not yet selected: what is pressed there is the
  // content, so a drag is a marquee, and only a click selects what was hit.
  if (hitId.empty() || (canvas && !selected)) {
    armMarquee(pressPos);
    deferClick(pressPos, hitId, toggle);
  } else if (toggle) {
    _selection->pick(PhSelectionModel::Kind::Node2d, sceneId,
                     std::span(&hitId, 1), PhSelectOp::Toggle);
  } else if (selected) {
    // Pressing one of the set keeps the set, so it can be dragged as one; a
    // click that does not drag picks that one out of it.
    deferClick(pressPos, hitId, false);
  } else {
    _selection->pick(PhSelectionModel::Kind::Node2d, sceneId,
                     std::span(&hitId, 1), PhSelectOp::Replace);
  }
}

void PhScene2dView::deferClick(const QPointF &pressPos,
                               const std::string &hitId, bool toggle) {
  _clickPending = true;
  _clickPos = pressPos;
  _clickId = hitId;
  _clickToggle = toggle;
  // The pick went through the scene, and a quick click can be over before it
  // came back: the release has gone by already, so this was the click.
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
  _selection->pick(PhSelectionModel::Kind::Node2d, baseSceneId(), ids,
                   _clickToggle ? PhSelectOp::Toggle : PhSelectOp::Replace);
}

void PhScene2dView::onAfterMouseMove() { refreshViewState(true); }

void PhScene2dView::onAfterMouseRelease(const PhMouseButtonEvent &event) {
  if (event.button == PhMouseButtonEvent::Button::Left)
    finishClick(QPointF(event.x, event.y));
  refreshViewState(true);
}

void PhScene2dView::onMarqueeFinished(const QRectF &rect, uint32_t modifiers) {
  _clickPending = false;
  if (!_hasScene2d || !_selection)
    return;
  const std::string sceneId = baseSceneId();
  const bool add = (modifiers & PhModCtrl) != 0;
  if (_toolMode == Edit && _editComponent) {
    runSceneTask([editor = _editComponent, rect, add](PhScene &) {
      editor->selectPointsInRect(
          {static_cast<float>(rect.left()), static_cast<float>(rect.top())},
          {static_cast<float>(rect.right()), static_cast<float>(rect.bottom())},
          add);
    });
    return;
  }
  QPointer<PhScene2dView> view(this);
  QPointer<PhSelectionModel> selection(_selection);
  postSceneTask([view, selection, sceneId, rect, add](PhScene &scene) {
    if (scene.getSceneType() != PhScene::SceneType::Scene2D)
      return;
    auto &scene2d = static_cast<PhScene2d &>(scene);
    std::vector<std::string> hitIds;
    for (auto *node : scene2d.pickNodesInRect(
             scene2d.viewportToWorld(static_cast<float>(rect.left()),
                                     static_cast<float>(rect.top())),
             scene2d.viewportToWorld(static_cast<float>(rect.right()),
                                     static_cast<float>(rect.bottom())),
             static_cast<uint32_t>(PhNode2dFlag::NotSelectable)))
      hitIds.push_back(node->getId());
    if (view && selection)
      QMetaObject::invokeMethod(
          view,
          [view, selection, sceneId, hitIds, add] {
            if (!view || view->baseSceneId() != sceneId || !selection)
              return;
            selection->pick(PhSelectionModel::Kind::Node2d, sceneId, hitIds,
                            add ? PhSelectOp::Add : PhSelectOp::Replace);
          },
          Qt::QueuedConnection);
  });
}
void PhScene2dView::onAfterWheelScroll() { refreshViewState(true); }

void PhScene2dView::onNavDragBegin() {
  auto controller = _canvasController;
  if (!controller)
    return;
  postSceneTask([controller](PhScene &) { controller->beginGesture(); });
}

void PhScene2dView::onNavDrag(NavTool tool, float dx, float dy) {
  auto controller = _canvasController;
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
  pushSnapEnabled();
  updateRuntimeRenderRequest();
}

void PhScene2dView::onObjectDirectoryChanged(
    const PhSceneObjectDirectory &directory) {
  bool editable = false;
  bool croppable = false;
  if (!_selectedObjectId.empty()) {
    for (const auto *component : directory.childObjects(
             _selectedObjectId, PhSceneObjectKind::Component2d)) {
      PhTypeInfo *type = PhTypeRegistry::getTypeByName(component->typeName);
      editable = editable || !phEditComponentFor(type).empty();
      croppable = croppable || phIsCroppable2d(type);
    }
  }
  setSelectionEditable(editable);
  setSelectionCroppable(croppable);
  if (!editable && _toolMode == Edit)
    setToolMode(Select);
  if (!croppable && _toolMode == Crop)
    setToolMode(Select);
}

void PhScene2dView::mouseDoubleClickEvent(QMouseEvent *e) {
  if (e->button() != Qt::LeftButton || !_hasScene2d) {
    PhSceneView::mouseDoubleClickEvent(e);
    return;
  }
  e->accept();
  if (_toolMode == Crop) {
    setToolMode(Select);
    return;
  }
  if (_toolMode != Select || !_selectionCroppable || _selectedObjectId.empty())
    return;
  // Only on the picture itself: a double-click beside it is not about it.
  const std::string sceneId = baseSceneId();
  const std::string selectedId = _selectedObjectId;
  const QPointF at = e->position();
  QPointer<PhScene2dView> view(this);
  postSceneTask([view, sceneId, selectedId, at](PhScene &scene) {
    if (scene.getSceneType() != PhScene::SceneType::Scene2D)
      return;
    auto &scene2d = static_cast<PhScene2d &>(scene);
    PhNode2d *node = findNode2dById(&scene2d, selectedId);
    if (!node || !node->containsPoint(scene2d.viewportToWorld(
                     static_cast<float>(at.x()), static_cast<float>(at.y()))))
      return;
    if (view)
      QMetaObject::invokeMethod(
          view,
          [view, sceneId, selectedId] {
            if (view && view->baseSceneId() == sceneId &&
                view->_selectedObjectId == selectedId &&
                view->_toolMode == Select && view->_selectionCroppable)
              view->setToolMode(Crop);
          },
          Qt::QueuedConnection);
  });
}

void PhScene2dView::onPreRender() {}

void PhScene2dView::doRender() {}

QSGNode *PhScene2dView::doUpdatePaintNode(QSGNode *oldNode) {
  QSGNode *root = oldNode;
  if (!root) {
    root = new QSGNode();
    auto *sceneNode = new PhSceneFrameNode(this);
    root->appendChildNode(sceneNode);
    _sceneNode = sceneNode;
  }

  _sceneNode->sync(latestRuntimeFrame(), QRectF(0, 0, width(), height()),
                   sharedSurface());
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
  request.selectedObjectIds = _selectedObjectIds;
  request.editorView = true;
  request.enabled = request.width > 0 && request.height > 0;
  setRuntimeRenderRequest(std::move(request));
}

// ---------------------------------------------------------------------------
// Drop item
// ---------------------------------------------------------------------------
std::vector<PhVector2f> PhScene2dView::dropPoints(const QPointF &at,
                                                  size_t count) const {
  std::vector<PhVector2f> points;
  for (size_t i = 0; i < count; ++i) {
    const qreal step = kDropStepPx * static_cast<qreal>(i);
    const QPointF w = viewportToWorld(at + QPointF(step, step));
    points.emplace_back(static_cast<float>(w.x()), static_cast<float>(w.y()));
  }
  return points;
}

void PhScene2dView::dropItem(const QString &descriptor, qreal vpX, qreal vpY) {
  if (!_hasScene2d)
    return;

  // A preview up for this drag is what lands, where it was shown; without
  // one the items are made now.
  std::vector<std::string> holderIds;
  if (!_dropPreviewId.empty() && _dropPreviewDescriptor == descriptor) {
    holderIds = std::exchange(_dropPreviewHolderIds, {});
    _dropPreviewId.clear();
    _dropPreviewDescriptor.clear();
    _dropPreviewMovePending = false;
  } else {
    endDropPreview();
  }
  auto made = std::make_shared<std::vector<std::unique_ptr<PhNode2d>>>();
  if (holderIds.empty()) {
    auto *drops = PhEngine::getInstance().getSubsystem<PhDropServer>();
    if (!drops)
      return;
    for (const PhDragItem &item : PhDragItem::parseAll(descriptor))
      if (auto outcome =
              drops->resolve(PhDropTarget::Scene2d, item.toPayload());
          outcome.node2d)
        made->push_back(std::move(outcome.node2d));
    if (made->empty())
      return;
  }
  insertAt(std::move(made), std::move(holderIds), QPointF(vpX, vpY));
}

void PhScene2dView::addObjectAt(const QString &presetId, const QPointF &at,
                                const std::string &parentId) {
  if (!_hasScene2d)
    return;
  auto node = presetId.isEmpty() ? std::make_unique<PhNode2d>("Node")
                                 : phMakePresetNode2d(presetId.toStdString());
  if (!node)
    return;
  auto made = std::make_shared<std::vector<std::unique_ptr<PhNode2d>>>();
  made->push_back(std::move(node));
  insertAt(std::move(made), {}, at, parentId);
}

void PhScene2dView::pickForContextMenu(const QPointF &at) {
  const std::string sceneId = baseSceneId();
  QPointer<PhScene2dView> view(this);
  // What a left click there would select.
  postSceneTask([view, sceneId, at](PhScene &scene) {
    ContextTarget target;
    if (scene.getSceneType() == PhScene::SceneType::Scene2D) {
      auto &scene2d = static_cast<PhScene2d &>(scene);
      if (PhNode2d *hit = scene2d.pickNode(
              scene2d.viewportToWorld(static_cast<float>(at.x()),
                                      static_cast<float>(at.y())),
              static_cast<uint32_t>(PhNode2dFlag::NotSelectable)))
        target = {hit->getId(), hit->getName()};
    }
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

void PhScene2dView::insertAt(
    std::shared_ptr<std::vector<std::unique_ptr<PhNode2d>>> made,
    std::vector<std::string> holderIds, const QPointF &at,
    std::string parentId) {
  const auto points =
      dropPoints(at, holderIds.empty() ? made->size() : holderIds.size());

  auto *cs = PhEngine::getInstance().getSubsystem<PhCommandServer>();
  const std::string sceneId = baseSceneId();
  QPointer<PhScene2dView> view(this);
  QPointer<PhSelectionModel> selection(_selection);

  // New nodes go last among the target's children (in front), in the order
  // they were dragged, each where dropParent puts it and positioned in that
  // parent's frame.
  auto insertedIds = std::make_shared<std::vector<std::string>>();
  runSceneTask(
      [cs, made, holderIds, points, parentId, insertedIds](PhScene &scene) {
        if (scene.getSceneType() != PhScene::SceneType::Scene2D)
          return;
        auto &scene2d = static_cast<PhScene2d &>(scene);
        if (!scene2d.getRootNode())
          return;
        std::vector<std::unique_ptr<PhNode2d>> nodes;
        if (!holderIds.empty()) {
          // Out of the preview: one item to a holder, in dragged order.
          for (const std::string &id : holderIds) {
            PhNode2d *holder = findNode2dById(&scene, id);
            PhNode2d *item =
                holder && holder->getChildCount() > 0 ? holder->getChild(0)
                                                      : nullptr;
            if (item)
              holder->removeChild(item);
            nodes.emplace_back(item);
            deleteNode(holder);
          }
        } else {
          nodes = std::move(*made);
        }

        PhCommandGroupScope group(cs, nodes.size(), "Add Items");
        for (size_t i = 0; i < nodes.size() && i < points.size(); ++i) {
          if (!nodes[i])
            continue;
          PhNode2d *inserted = nodes[i].get();
          PhNode2d *parent = findNode2dById(&scene, parentId);
          if (!parent)
            parent = dropParent(scene2d, *inserted, points[i]);
          placeUnder(*inserted, *parent, points[i]);
          // Named apart from what is there, as the outliner names what it adds.
          inserted->setName(phUniqueChildName(parent, inserted->getName()));
          insertedIds->push_back(inserted->getId());
          const std::string name = inserted->getName();
          if (cs)
            cs->execute(std::make_unique<PhInsertNodeCommand<PhNode2d>>(
                parent, std::move(nodes[i]), "Add " + name));
          else
            parent->addChild(nodes[i].release());
          if (scene.getSceneState() == PhScene::SceneState::Running)
            inserted->start();
        }
      },
      // After the publish: the outliner and the panel read the directory.
      [view, selection, sceneId, insertedIds] {
        if (!view || view->baseSceneId() != sceneId || insertedIds->empty())
          return;
        if (selection)
          selection->pick(PhSelectionModel::Kind::Node2d, sceneId, *insertedIds,
                          PhSelectOp::Replace);
        else
          view->setSelectedNodeId(insertedIds->front());
        view->update();
      });
}

void PhScene2dView::beginDropPreview(const QString &descriptor, qreal vpX,
                                     qreal vpY) {
  endDropPreview();
  if (!_hasScene2d)
    return;
  auto *drops = PhEngine::getInstance().getSubsystem<PhDropServer>();
  if (!drops)
    return;

  // An editor-only holder for each item, the node the drop would insert under
  // it: the items of a set can land in different canvases, and each holder
  // goes into the one its item is over.
  auto holders = std::make_shared<std::vector<std::unique_ptr<PhNode2d>>>();
  std::vector<std::string> ids;
  for (const PhDragItem &item : PhDragItem::parseAll(descriptor))
    if (auto outcome = drops->resolve(PhDropTarget::Scene2d, item.toPayload());
        outcome.node2d) {
      auto holder = std::make_unique<PhNode2d>(kDropPreviewName);
      holder->setFlags(kDropPreviewFlags);
      holder->addChild(outcome.node2d.release());
      ids.push_back(holder->getId());
      holders->push_back(std::move(holder));
    }
  if (holders->empty())
    return;

  _dropPreviewHolderIds = ids;
  _dropPreviewId = ids.front();
  _dropPreviewDescriptor = descriptor;
  _dropPreviewPos = QPointF(vpX, vpY);
  _dropPreviewMovePending = false;
  _dropPreviewMoveInFlight = true;
  QPointer<PhScene2dView> view(this);
  runSceneTask(
      [holders, points = dropPoints(_dropPreviewPos, holders->size())](
          PhScene &scene) {
        if (scene.getSceneType() != PhScene::SceneType::Scene2D)
          return;
        auto &scene2d = static_cast<PhScene2d &>(scene);
        if (!scene2d.getRootNode())
          return;
        // One preview at a time: any left behind (a drag that ended where
        // nothing heard of it) goes first.
        std::vector<PhNode2d *> parents{scene2d.getRootNode()};
        for (auto *canvas : scene2d.getCanvases())
          parents.push_back(canvas);
        for (auto *parent : parents)
          for (size_t i = parent->getChildCount(); i-- > 0;)
            if (PhNode2d *stale = parent->getChild(i);
                stale->getName() == kDropPreviewName &&
                stale->getFlags() == kDropPreviewFlags)
              deleteNode(stale);

        for (size_t i = 0; i < holders->size() && i < points.size(); ++i) {
          PhNode2d *holder = (*holders)[i].release();
          PhNode2d *item = holder->getChild(0);
          dropParent(scene2d, *item, points[i])->addChild(holder);
          placeUnder(*item, *holder, points[i]);
        }
      },
      [view] {
        if (view)
          view->dropPreviewMoveLanded();
      });
}

void PhScene2dView::sendDropPreviewMove() {
  QPointer<PhScene2dView> view(this);
  runSceneTask(
      [ids = _dropPreviewHolderIds,
       points = dropPoints(_dropPreviewPos, _dropPreviewHolderIds.size())](
          PhScene &scene) {
        if (scene.getSceneType() != PhScene::SceneType::Scene2D)
          return;
        auto &scene2d = static_cast<PhScene2d &>(scene);
        for (size_t i = 0; i < ids.size() && i < points.size(); ++i) {
          PhNode2d *holder = findNode2dById(&scene, ids[i]);
          if (!holder || holder->getChildCount() == 0)
            continue;
          PhNode2d *item = holder->getChild(0);
          // Over another canvas now: into that one, as the drop would be.
          PhNode2d *parent = dropParent(scene2d, *item, points[i]);
          if (holder->getParent() != parent) {
            if (auto *old = holder->getParent())
              old->removeChild(holder);
            parent->addChild(holder);
          }
          placeUnder(*item, *holder, points[i]);
        }
      },
      [view] {
        if (view)
          view->dropPreviewMoveLanded();
      });
}

void PhScene2dView::endDropPreview() {
  if (_dropPreviewId.empty())
    return;
  auto ids = std::exchange(_dropPreviewHolderIds, {});
  _dropPreviewId.clear();
  _dropPreviewDescriptor.clear();
  _dropPreviewMovePending = false;
  postSceneTask([ids](PhScene &scene) {
    for (const std::string &id : ids)
      deleteNode(findNode2dById(&scene, id));
  });
  update();
}

static void registerQmlTypes_PhScene2dView() {
  qmlRegisterType<PhScene2dView>("Phantom", 1, 0, "PhScene2dView");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhScene2dView)
