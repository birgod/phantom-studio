#include "viewport/PhSceneCompositeView.hpp"

#include "PhEditor.hpp"
#include "common/PhDragItem.hpp"
#include "viewport/PhInputTranslator.hpp"
#include <PhEngine.hpp>
#include <command/PhCommandServer.hpp>
#include <command/node/PhInsertNodeCommand.hpp>
#include <core/PhImage.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/PhComponentRules.hpp>
#include <scene/PhDropServer.hpp>
#include <scene/PhObjectPreset.hpp>
#include <scene/PhSceneEdits.hpp>
#include <scene/PhSceneObjectDirectory.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhCroppableLayer.hpp>
#include <scene/composite/components/PhShapeProvider2d.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>

#include <QCoreApplication>
#include <QImage>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QPointer>
#include <QQmlEngine>
#include <QQuickWindow>
#include <utility>

namespace {
PhLayer *findLayerById(PhScene *scene, const std::string &id) {
  if (!scene || scene->sceneType() != PhScene::SceneType::SceneComposite ||
      id.empty())
    return nullptr;
  return dynamic_cast<PhLayer *>(scene->findObjectById(id));
}

// The later items of a set dropped at once step down-right from the cursor,
// so they do not land in one stack.
constexpr qreal kDropStepPx = 24.0;

// The drop preview: drawn by the editor's view and never into a canvas, so no
// output shows it (EditorOnly, see phCollectEditorOnlyDrawLayers); kept out
// of the outliner, the file and the modified check, and never picked.
constexpr const char *kDropPreviewName = "DropPreview";
constexpr uint32_t kDropPreviewFlags =
    static_cast<uint32_t>(PhNodeFlag::EditorOnly) |
    static_cast<uint32_t>(PhNodeFlag::HiddenInHierarchy) |
    static_cast<uint32_t>(PhNodeFlag::NotSerializable) |
    static_cast<uint32_t>(PhNodeFlag::NotSelectable);

// What a node dropped at world point `w` goes under: a canvas at the scene
// root; other content into the canvas for that place.
PhLayer *dropParent(PhSceneComposite &scene, const PhLayer &node,
                    const PhVector2f &w) {
  PhLayer *root = scene.rootLayer();
  if (node.getComponent<PhCanvasLayerComponent>())
    return root;
  PhLayer *canvas = scene.canvasFor(w);
  return canvas ? canvas : root;
}

// Put `node` at world point `w` in the frame of `parent` (which it need not be
// in yet).
void placeUnder(PhLayer &node, const PhLayer &parent, const PhVector2f &w) {
  const PhMatrix4f inv = parent.worldMatrix().inverse();
  node.setPosition({inv(0, 0) * w.x() + inv(0, 1) * w.y() + inv(0, 3),
                    inv(1, 0) * w.x() + inv(1, 1) * w.y() + inv(1, 3)});
}

// What the box tool makes in a mode that has it.
std::optional<PhBoxToolLayerComponent::Makes>
makesIn(PhSceneCompositeView::ToolMode mode) {
  using Makes = PhBoxToolLayerComponent::Makes;
  switch (mode) {
  case PhSceneCompositeView::Rectangle:
    return Makes::Rectangle;
  case PhSceneCompositeView::Ellipse:
    return Makes::Ellipse;
  case PhSceneCompositeView::Polygon:
    return Makes::Polygon;
  case PhSceneCompositeView::Star:
    return Makes::Star;
  case PhSceneCompositeView::Text:
    return Makes::Text;
  default:
    return std::nullopt;
  }
}

void deleteNode(PhLayer *node) {
  if (auto *parent = node ? node->parent() : nullptr)
    parent->takeChild(node);
}
} // namespace

// ---------------------------------------------------------------------------
// PhSceneCompositeView
// ---------------------------------------------------------------------------
PhSceneCompositeView::PhSceneCompositeView(QQuickItem *parent)
    : PhSceneView(parent) {
  connect(this, &PhSceneCompositeView::viewChanged, this,
          &PhSceneCompositeView::writingRectChanged);
}

PhSceneCompositeView::~PhSceneCompositeView() = default;

void PhSceneCompositeView::setSceneId(std::string sceneId) {
  // Taken out of the scene it is in, before the view leaves it.
  if (baseSceneId() != sceneId)
    endDropPreview();
  finishWriting();
  if (_toolMode == Pen)
    detachPen();
  detachBoxTool();
  if (_hasSceneComposite && _canvasController) {
    auto controller = _canvasController;
    runSceneTask([controller](PhScene &scene) {
      if (scene.sceneType() != PhScene::SceneType::SceneComposite)
        return;
      auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
      sceneComposite.rootLayer()->removeComponent(controller.get());
    });
  }

  _hasSceneComposite = !sceneId.empty();
  if (!_hasSceneComposite) {
    _selectedObjectIds.clear();
    _selectedObjectId.clear();
    _editComponent.reset();
    setSelectionEditable(false);
    setSelectionCroppable(false);
    setSelectionHasGradient(false);
    _viewZoom = 1.0f;
    _viewOffset = QPointF(0.0, 0.0);
  }
  PhSceneView::setSceneId(std::move(sceneId));

  if (_hasSceneComposite) {
    if (!_canvasController)
      _canvasController = std::make_shared<PhCanvasControllerLayerComponent>();
    auto controller = _canvasController;
    runSceneTask([controller](PhScene &scene) {
      if (scene.sceneType() != PhScene::SceneType::SceneComposite)
        return;
      auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
      sceneComposite.rootLayer()->addComponent(controller);
    });
    if (_toolMode == Pen)
      attachPen();
    attachBoxTool();
    _pendingViewFit = true;
    refreshViewState(false);
    pushSnapEnabled();
  }

  // A view laid out before it was given the scene saw its resize go by
  // unheeded (onViewportResized waits for a scene), so the scene still has the
  // size it last had -- 800x600 when new. Overlays sized by it, such as the
  // gizmo's scissors, then fell outside a smaller render target.
  if (_hasSceneComposite && width() > 0 && height() > 0)
    onViewportResized(static_cast<uint32_t>(width()),
                      static_cast<uint32_t>(height()));
  else
    updateRuntimeRenderRequest();
}

void PhSceneCompositeView::clearScene() { setSceneId({}); }

void PhSceneCompositeView::setSelectedNodeId(std::string objectId) {
  if (_selectedObjectId == objectId)
    return;

  if (_isWriting && objectId != _writtenId)
    finishWriting();
  detachOverlays();
  // The editor belongs to the node that was selected; the new one resolves its
  // own (or none). Dropping it here keeps nudge/delete from reaching a detached
  // overlay in the window before attachOverlay's callback lands.
  _editComponent.reset();
  _selectedObjectId = std::move(objectId);
  attachOverlay(_selectedObjectId);

  // The selected node shows the gizmo instead of the hover highlight
  if (_hasSceneComposite) {
    const std::string selectedId = _selectedObjectId;
    runSceneTask([selectedId](PhScene &scene) {
      if (scene.sceneType() != PhScene::SceneType::SceneComposite)
        return;
      auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
      auto *hoverLayer = sceneComposite.hoverLayer();
      if (hoverLayer && hoverLayer->id() == selectedId)
        sceneComposite.setHoverLayer(nullptr);
    });
  }
  updateRuntimeRenderRequest();
  update();
}

void PhSceneCompositeView::detachOverlays() {
  if (!_hasSceneComposite)
    return;
  auto gizmo = _gizmoComponent;
  auto editor = _editComponent;
  auto crop = _cropComponent;
  auto gradient = _gradientComponent;
  runSceneTask([gizmo, editor, crop, gradient](PhScene &scene) {
    if (scene.sceneType() != PhScene::SceneType::SceneComposite)
      return;
    auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
    if (gradient)
      gradient->finish();
    for (PhLayerComponent *overlay :
         {static_cast<PhLayerComponent *>(gizmo.get()),
          static_cast<PhLayerComponent *>(editor.get()),
          static_cast<PhLayerComponent *>(crop.get()),
          static_cast<PhLayerComponent *>(gradient.get())}) {
      if (!overlay)
        continue;
      sceneComposite.removePriorityEventHandler(overlay);
      // Off the node itself, which an undo may have taken out of the scene.
      if (auto *node = overlay->ownerNode())
        node->removeComponent(overlay);
    }
  });
}

std::string
PhSceneCompositeView::editComponentTypeFor(PhSceneComposite &scene,
                                           const std::string &nodeId) {
  auto *node = findLayerById(&scene, nodeId);
  if (!node)
    return {};
  // The node holds at most one shape provider, so the editor it names is
  // unambiguous -- that is what makes a single Edit mode possible.
  for (auto *component : node->allComponents()) {
    if (!dynamic_cast<PhShapeProvider2d *>(component))
      continue;
    auto editType = phEditComponentFor(component->typeInfo());
    if (!editType.empty())
      return editType;
  }
  return {};
}

void PhSceneCompositeView::attachPen() {
  if (!_penComponent)
    _penComponent = std::make_shared<PhPenLayerComponent>();
  runPen([pen = _penComponent](PhPenLayerComponent &, PhSceneComposite &scene) {
    scene.rootLayer()->addComponent(pen);
    scene.addPriorityEventHandler(pen.get());
    scene.setHoverLayer(nullptr);
  });
}

void PhSceneCompositeView::detachPen() {
  runPen([](PhPenLayerComponent &pen, PhSceneComposite &scene) {
    pen.finish();
    pen.leave();
    scene.removePriorityEventHandler(&pen);
    scene.rootLayer()->removeComponent(&pen);
  });
}

void PhSceneCompositeView::runPen(
    std::function<void(PhPenLayerComponent &, PhSceneComposite &)> run) {
  if (!_penComponent)
    return;
  auto drawn = std::make_shared<std::string>();
  QPointer<PhSceneCompositeView> view(this);
  runSceneTask(
      [pen = _penComponent, run = std::move(run), drawn](PhScene &scene) {
        if (scene.sceneType() != PhScene::SceneType::SceneComposite)
          return;
        run(*pen, static_cast<PhSceneComposite &>(scene));
        *drawn = pen->takeDrawn();
      },
      // After the publish, as for what is dropped (insertAt).
      [view, drawn, sceneId = baseSceneId()] {
        if (!view || drawn->empty() || view->baseSceneId() != sceneId)
          return;
        if (view->_selection)
          view->_selection->pick(PhSelectionModel::Kind::Node, sceneId,
                                 std::span(drawn.get(), 1),
                                 PhSelectOp::Replace);
        else
          view->setSelectedNodeId(*drawn);
        view->update();
      });
}

bool PhSceneCompositeView::isDrawingTool() const {
  return _toolMode == Pen || makesIn(_toolMode).has_value();
}

void PhSceneCompositeView::attachBoxTool() {
  const auto makes = makesIn(_toolMode);
  if (!makes || !_hasSceneComposite)
    return;
  if (!_boxTool)
    _boxTool = std::make_shared<PhBoxToolLayerComponent>();
  runSceneTask([tool = _boxTool, makes = *makes](PhScene &scene) {
    if (scene.sceneType() != PhScene::SceneType::SceneComposite)
      return;
    auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
    tool->setMakes(makes);
    sceneComposite.rootLayer()->addComponent(tool);
    sceneComposite.addPriorityEventHandler(tool.get());
    sceneComposite.setHoverLayer(nullptr);
  });
}

void PhSceneCompositeView::detachBoxTool() {
  if (!_boxTool || !_hasSceneComposite || !makesIn(_toolMode))
    return;
  runSceneTask([tool = _boxTool](PhScene &scene) {
    if (scene.sceneType() != PhScene::SceneType::SceneComposite)
      return;
    auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
    tool->cancel();
    tool->leave();
    sceneComposite.removePriorityEventHandler(tool.get());
    sceneComposite.rootLayer()->removeComponent(tool.get());
  });
}

void PhSceneCompositeView::takeDrawn() {
  if (!_boxTool)
    return;
  auto drawn = std::make_shared<PhBoxToolLayerComponent::Drawn>();
  QPointer<PhSceneCompositeView> view(this);
  runSceneTask(
      [tool = _boxTool, drawn](PhScene &) { *drawn = tool->takeDrawn(); },
      [view, drawn, mode = _toolMode, sceneId = baseSceneId()] {
        if (!view || drawn->layerId.empty() || view->baseSceneId() != sceneId)
          return;
        if (view->_selection)
          view->_selection->pick(PhSelectionModel::Kind::Node, sceneId,
                                 std::span(&drawn->layerId, 1),
                                 PhSelectOp::Replace);
        else
          view->setSelectedNodeId(drawn->layerId);
        // To move it, or to say what it says.
        if (view->_toolMode == mode)
          view->setToolMode(Select);
        if (mode == Text)
          view->beginWriting(drawn->layerId, drawn->isNew);
        view->update();
      });
}

bool PhSceneCompositeView::cancelDrawing() {
  if (!_boxTool || !_boxTool->isDragging())
    return false;
  runSceneTask([tool = _boxTool](PhScene &) { tool->cancel(); });
  return true;
}

void PhSceneCompositeView::beginWriting(const std::string &layerId,
                                        bool isNew) {
  finishWriting();
  auto writing = std::make_shared<PhTextWriting>();
  auto at = std::make_shared<std::optional<PhRectf>>();
  QPointer<PhSceneCompositeView> view(this);
  runSceneTask(
      [writing, at, layerId, isNew](PhScene &scene) {
        if (scene.sceneType() != PhScene::SceneType::SceneComposite)
          return;
        auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
        if (writing->begin(sceneComposite, layerId, isNew))
          *at = writing->bounds(sceneComposite);
      },
      [view, writing, at, layerId, sceneId = baseSceneId()] {
        if (!view || !*at || view->baseSceneId() != sceneId ||
            view->_selectedObjectId != layerId)
          return;
        view->_writing = writing;
        view->_writtenId = layerId;
        view->_isWriting = true;
        view->showWritingAt(**at);
        emit view->writingChanged();
        emit view->writingStarted(QString::fromStdString(writing->before()));
      });
}

void PhSceneCompositeView::writeText(const QString &text) {
  if (!_isWriting)
    return;
  auto at = std::make_shared<std::optional<PhRectf>>();
  QPointer<PhSceneCompositeView> view(this);
  runSceneTask(
      [writing = _writing, at, now = text.toStdString()](PhScene &scene) {
        auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
        if (writing->write(sceneComposite, now))
          *at = writing->bounds(sceneComposite);
      },
      [view, at, writing = _writing] {
        if (!view || !view->_isWriting || view->_writing != writing)
          return;
        if (*at)
          view->showWritingAt(**at);
        else
          view->finishWriting(); // its layer is gone
      });
  update();
}

void PhSceneCompositeView::finishWriting() {
  if (!_isWriting)
    return;
  _isWriting = false;
  _writtenId.clear();
  runSceneTask([writing = std::exchange(_writing, nullptr)](PhScene &scene) {
    writing->finish(static_cast<PhSceneComposite &>(scene));
  });
  emit writingChanged();
  update();
}

void PhSceneCompositeView::showWritingAt(const PhRectf &world) {
  _writingAt = QRectF(world.x(), world.y(), world.width(), world.height());
  emit writingRectChanged();
}

QRectF PhSceneCompositeView::writingRect() const {
  if (!_isWriting)
    return {};
  const qreal zoom = _viewZoom;
  return {_writingAt.left() * zoom + width() * 0.5 + _viewOffset.x(),
          height() * 0.5 + _viewOffset.y() - _writingAt.bottom() * zoom,
          _writingAt.width() * zoom, _writingAt.height() * zoom};
}

bool PhSceneCompositeView::isDrawingPath() const {
  return _toolMode == Pen && _penComponent && _penComponent->isDrawing();
}

void PhSceneCompositeView::finishPath() {
  runPen([](PhPenLayerComponent &pen, PhSceneComposite &) { pen.finish(); });
}

void PhSceneCompositeView::takeBackPathPoint() {
  runPen([](PhPenLayerComponent &pen, PhSceneComposite &) { pen.takeBack(); });
}

bool PhSceneCompositeView::event(QEvent *e) {
  // While a path is drawn, undoing is taking its last point back: the key is
  // the view's then, and not the window's shortcut.
  if (e->type() == QEvent::ShortcutOverride && isDrawingPath() &&
      static_cast<QKeyEvent *>(e)->matches(QKeySequence::Undo)) {
    e->accept();
    return true;
  }
  return PhSceneView::event(e);
}

std::shared_ptr<PhShapeEditLayerComponent> PhSceneCompositeView::modeTool() {
  if (_toolMode == Crop) {
    if (!_cropComponent)
      _cropComponent = std::make_shared<PhCropEditLayerComponent>();
    return _cropComponent;
  }
  if (_toolMode == Gradient) {
    if (!_gradientComponent)
      _gradientComponent = std::make_shared<PhGradientEditLayerComponent>();
    return _gradientComponent;
  }
  return nullptr;
}

void PhSceneCompositeView::attachOverlay(const std::string &nodeId) {
  if (_toolMode == Pen)
    runPen([nodeId](PhPenLayerComponent &pen, PhSceneComposite &) {
      pen.setContinued(nodeId);
    });
  if (nodeId.empty() || !_hasSceneComposite) {
    setSelectionEditable(false);
    return;
  }
  if (isDrawingTool())
    return;

  if (_toolMode == Edit) {
    // The editor is chosen by the node, not by the tool: resolve its shape
    // provider's PhMeta::EditComponent and build that. Resolution has to happen
    // on the runtime thread, so the component comes back through the callback.
    QPointer<PhSceneCompositeView> view(this);
    const std::string sceneId = baseSceneId();
    runSceneTask([view, sceneId, nodeId](PhScene &scene) {
      if (scene.sceneType() != PhScene::SceneType::SceneComposite)
        return;
      auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
      const std::string editType = editComponentTypeFor(sceneComposite, nodeId);
      std::shared_ptr<PhShapeEditLayerComponent> editor;
      if (!editType.empty())
        editor = std::dynamic_pointer_cast<PhShapeEditLayerComponent>(
            phCreateComponentInstance<PhLayerComponent>(editType));
      if (editor) {
        auto *node = findLayerById(&sceneComposite, nodeId);
        if (node)
          node->addComponent(editor);
        // A shape that is no path has nothing to take hold of.
        if (node && !editor->hasTarget()) {
          node->removeComponent(editor.get());
          editor = nullptr;
        }
      }
      if (editor)
        sceneComposite.addPriorityEventHandler(editor.get());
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

  if (auto tool = modeTool()) {
    QPointer<PhSceneCompositeView> view(this);
    const std::string sceneId = baseSceneId();
    runSceneTask([view, sceneId, nodeId, tool,
                  mode = _toolMode](PhScene &scene) {
      if (scene.sceneType() != PhScene::SceneType::SceneComposite)
        return;
      auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
      auto *node = findLayerById(&sceneComposite, nodeId);
      if (node) {
        node->addComponent(tool);
        sceneComposite.addPriorityEventHandler(tool.get());
      }
      const bool inUse = node && tool->hasTarget();
      if (inUse || !view)
        return;
      // Selected something with no picture to crop, or no gradient (from the
      // outliner, say): back to Select, as Edit does, rather than an overlay
      // with nothing on.
      QMetaObject::invokeMethod(
          view,
          [view, sceneId, nodeId, mode] {
            if (view && view->baseSceneId() == sceneId &&
                view->_selectedObjectId == nodeId && view->_toolMode == mode)
              view->setToolMode(Select);
          },
          Qt::QueuedConnection);
    });
    return;
  }

  if (!_gizmoComponent)
    _gizmoComponent = std::make_shared<PhTransformGizmoLayerComponent>();
  auto gizmo = _gizmoComponent;
  runSceneTask([gizmo, nodeId](PhScene &scene) {
    if (scene.sceneType() != PhScene::SceneType::SceneComposite)
      return;
    auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
    if (auto *node = findLayerById(&sceneComposite, nodeId))
      node->addComponent(gizmo);
    sceneComposite.addPriorityEventHandler(gizmo.get());
  });
}

void PhSceneCompositeView::setSelectionEditable(bool editable) {
  if (_selectionEditable == editable)
    return;
  _selectionEditable = editable;
  emit selectionEditableChanged();
}

void PhSceneCompositeView::setSelectionCroppable(bool croppable) {
  if (_selectionCroppable == croppable)
    return;
  _selectionCroppable = croppable;
  emit selectionCroppableChanged();
}

void PhSceneCompositeView::setSelectionHasGradient(bool has) {
  if (_selectionHasGradient == has)
    return;
  _selectionHasGradient = has;
  emit selectionHasGradientChanged();
}

void PhSceneCompositeView::setSnapEnabled(bool enabled) {
  if (_snapEnabled == enabled)
    return;
  _snapEnabled = enabled;
  pushSnapEnabled();
  emit snapEnabledChanged();
}

void PhSceneCompositeView::pushSnapEnabled() {
  if (!_hasSceneComposite)
    return;
  const bool enabled = _snapEnabled;
  runSceneTask([enabled](PhScene &scene) {
    if (scene.sceneType() == PhScene::SceneType::SceneComposite)
      static_cast<PhSceneComposite &>(scene).setSnapEnabled(enabled);
  });
}

void PhSceneCompositeView::setToolMode(ToolMode mode) {
  if (mode == _toolMode)
    return;
  finishWriting();
  detachOverlays();
  if (_toolMode == Pen)
    detachPen();
  detachBoxTool();
  if (isDrawingTool())
    unsetCursor();
  _toolMode = mode;
  if (_toolMode == Pen)
    attachPen();
  attachBoxTool();
  if (isDrawingTool())
    setCursor(_toolMode == Text ? Qt::IBeamCursor : Qt::CrossCursor);
  _editComponent.reset();
  attachOverlay(_selectedObjectId);
  emit toolModeChanged();
  updateRuntimeRenderRequest();
  update();
}

void PhSceneCompositeView::nudgeEditSelection(int dirX, int dirY, bool fine) {
  auto editor = _editComponent;
  if (_toolMode != Edit || !editor)
    return;
  // World y is up, so a screen-up arrow (+dirY) maps to +world y.
  const float step = fine ? 0.1f : 1.0f;
  const float wx = static_cast<float>(dirX) * step;
  const float wy = static_cast<float>(dirY) * step;
  runSceneTask([editor, wx, wy](PhScene &scene) {
    if (scene.sceneType() == PhScene::SceneType::SceneComposite)
      editor->nudgeSelection(wx, wy);
  });
  update();
}

void PhSceneCompositeView::selectAllEditPoints() {
  if (!_editComponent)
    return;
  runSceneTask([editor = _editComponent](PhScene &) {
    constexpr float kEverywhere = 1e9f;
    editor->selectPointsInRect({-kEverywhere, -kEverywhere},
                               {kEverywhere, kEverywhere}, false);
  });
}

void PhSceneCompositeView::deleteEditSelection() {
  auto editor = _toolMode == Edit ? _editComponent : modeTool();
  if (!editor)
    return;
  runSceneTask([editor](PhScene &scene) {
    if (scene.sceneType() == PhScene::SceneType::SceneComposite)
      editor->removeSelection();
  });
  update();
}

void PhSceneCompositeView::setGradientColor(const QColor &color) {
  if (!_gradientComponent)
    return;
  runSceneTask([tool = _gradientComponent,
                chosen = PhColor(color.redF(), color.greenF(), color.blueF(),
                                 color.alphaF())](PhScene &) {
    tool->answerColorRequest(chosen);
  });
  update();
}

void PhSceneCompositeView::reflectSelection(
    const PhSelectionModel::Selection &selection) {
  const bool ours = selection.kind == PhSelectionModel::Kind::Node &&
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

float PhSceneCompositeView::viewZoom() const { return _viewZoom; }

QPointF PhSceneCompositeView::viewOffset() const { return _viewOffset; }

void PhSceneCompositeView::resetView() {
  postSceneTask([](PhScene &scene) {
    if (scene.sceneType() == PhScene::SceneType::SceneComposite)
      static_cast<PhSceneComposite &>(scene).fitView();
  });
  refreshViewState(true);
}

QPointF PhSceneCompositeView::viewportToWorld(const QPointF &vp) const {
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
void PhSceneCompositeView::onViewportResized(uint32_t w, uint32_t h) {
  if (!_hasSceneComposite)
    return;
  const bool fitView = _pendingViewFit && w > 0 && h > 0;
  if (fitView)
    _pendingViewFit = false;

  const std::string sceneId = baseSceneId();
  QPointer<PhSceneCompositeView> view(this);
  postSceneTask([view, sceneId, w, h, fitView](PhScene &scene) {
    if (scene.sceneType() != PhScene::SceneType::SceneComposite)
      return;
    auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
    sceneComposite.dispatchEvent(
        PhViewportResizeEvent{.width = w, .height = h});
    bool fitted = false;
    if (fitView && sceneComposite.viewZoom() == 1.0f &&
        sceneComposite.viewOffsetX() == 0.0f &&
        sceneComposite.viewOffsetY() == 0.0f) {
      sceneComposite.fitView();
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

void PhSceneCompositeView::onHoverLeft() {
  auto controller = _canvasController;
  postSceneTask([controller, pen = _penComponent, box = _boxTool,
                 gradient = _gradientComponent](PhScene &scene) {
    if (controller)
      controller->resetDrag(); // its release may have gone elsewhere
    if (pen)
      pen->leave();
    if (box)
      box->leave();
    if (gradient)
      gradient->leave();
    if (scene.sceneType() != PhScene::SceneType::SceneComposite)
      return;
    static_cast<PhSceneComposite &>(scene).setHoverLayer(nullptr);
  });
}

void PhSceneCompositeView::onHoverMoved(float x, float y) {
  // Nothing is picked with a tool that draws, which has its own cursor.
  if (!_hasSceneComposite || isDrawingTool())
    return;

  // Exactly one overlay is attached per mode, so every branch feeds the same
  // busy / cursor logic -- Select asks the gizmo, Edit asks whichever shape
  // editor the node resolved to, Crop and Gradient their tools (shape editors
  // too, as far as this goes).
  auto gizmo = _toolMode == Select ? _gizmoComponent : nullptr;
  std::shared_ptr<PhShapeEditLayerComponent> editor;
  if (_toolMode == Edit)
    editor = _editComponent;
  else
    editor = modeTool();
  const std::string selectedId = _selectedObjectId;
  const std::string sceneId = baseSceneId();
  QPointer<PhSceneCompositeView> view(this);
  postSceneLook(
      [view, gizmo, editor, selectedId, sceneId, x, y](PhScene &scene) {
        if (scene.sceneType() != PhScene::SceneType::SceneComposite)
          return false;
        auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
        PhLayer *hit = nullptr;
        const bool overlayBusy =
            (gizmo &&
             (gizmo->isDragging() ||
              gizmo->highlightHandle() != PhTransformGizmoLayerHandle::None)) ||
            (editor && editor->isDragging());
        if (!overlayBusy)
          hit = sceneComposite.pickLayer(
              sceneComposite.viewportToWorld(x, y),
              static_cast<uint32_t>(PhNodeFlag::NotSelectable));
        if (hit && hit->id() == selectedId)
          hit = nullptr;
        const bool isChanged = hit != sceneComposite.hoverLayer();
        if (isChanged)
          sceneComposite.setHoverLayer(hit);

        const PhCursorShape cursor = gizmo    ? gizmo->desiredCursor()
                                     : editor ? editor->desiredCursor()
                                              : PhCursorShape::Default;
        if (view)
          QMetaObject::invokeMethod(
              view,
              [view, sceneId, cursor] {
                if (!view || view->baseSceneId() != sceneId)
                  return;
                // The cursor only: the hover highlight comes with the next
                // frame.
                view->setCursor(toQtCursor(cursor));
              },
              Qt::QueuedConnection);
        return isChanged;
      });
}

std::function<size_t()> PhSceneCompositeView::pointerFeedback() const {
  // What one of these would draw follows the pointer.
  if (isDrawingTool())
    return {};
  // The gizmo changes the cursor alone.
  std::shared_ptr<PhShapeEditLayerComponent> editor;
  if (_toolMode == Edit)
    editor = _editComponent;
  else if (_toolMode == Crop)
    editor = _cropComponent;
  else if (_toolMode == Gradient)
    editor = _gradientComponent;
  return [editor]() -> size_t {
    if (!editor)
      return 0;
    return editor->highlighted() * 2 + (editor->isDragging() ? 1 : 0);
  };
}

void PhSceneCompositeView::onAfterMousePress(const PhMouseButtonEvent &event,
                                             bool consumed) {
  _clickPending = false;
  finishWriting();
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
    QPointer<PhSceneCompositeView> view(this);
    postSceneTask(
        [view, gizmo = _gizmoComponent, sceneId, pressPos](PhScene &scene) {
          if (scene.sceneType() != PhScene::SceneType::SceneComposite ||
              !gizmo->pressedBody())
            return;
          auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
          PhLayer *hit = sceneComposite.pickLayer(
              sceneComposite.viewportToWorld(static_cast<float>(pressPos.x()),
                                             static_cast<float>(pressPos.y())),
              static_cast<uint32_t>(PhNodeFlag::NotSelectable));
          if (!hit || !view)
            return;
          QMetaObject::invokeMethod(
              view,
              [view, sceneId, pressPos, hitId = hit->id()] {
                if (view && view->baseSceneId() == sceneId)
                  view->deferClick(pressPos, hitId, false);
              },
              Qt::QueuedConnection);
        });
  }
  // Shift/Alt+Left pans the view; don't let it change the selection. Nor does
  // a tool that draws, whatever became of the press.
  if (!consumed && !isDrawingTool() &&
      event.button == PhMouseButtonEvent::Button::Left &&
      !(event.modifiers & (PhModShift | PhModAlt)) && _selection) {
    const std::string sceneId = baseSceneId();
    const bool toggle = (event.modifiers & PhModCtrl) != 0;
    const QPointF pressPos(event.x, event.y);
    QPointer<PhSceneCompositeView> view(this);
    QPointer<PhSelectionModel> selection(_selection);
    postSceneTask([view, selection, sceneId, pressPos, toggle](PhScene &scene) {
      if (scene.sceneType() != PhScene::SceneType::SceneComposite)
        return;
      auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
      PhLayer *hit = sceneComposite.pickLayer(
          sceneComposite.viewportToWorld(static_cast<float>(pressPos.x()),
                                         static_cast<float>(pressPos.y())),
          static_cast<uint32_t>(PhNodeFlag::NotSelectable));
      const std::string hitId = hit ? hit->id() : std::string{};
      const bool canvas = hit && hit->getComponent<PhCanvasLayerComponent>();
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

void PhSceneCompositeView::pressSelect(const QPointF &pressPos, bool toggle,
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
  const bool selected = current.kind == PhSelectionModel::Kind::Node &&
                        current.isForSceneId(sceneId) &&
                        current.contains(hitId);
  // Empty space or a canvas not yet selected: what is pressed there is the
  // content, so a drag is a marquee, and only a click selects what was hit.
  if (hitId.empty() || (canvas && !selected)) {
    armMarquee(pressPos);
    deferClick(pressPos, hitId, toggle);
  } else if (toggle) {
    _selection->pick(PhSelectionModel::Kind::Node, sceneId,
                     std::span(&hitId, 1), PhSelectOp::Toggle);
  } else if (selected) {
    // Pressing one of the set keeps the set, so it can be dragged as one; a
    // click that does not drag picks that one out of it.
    deferClick(pressPos, hitId, false);
  } else {
    _selection->pick(PhSelectionModel::Kind::Node, sceneId,
                     std::span(&hitId, 1), PhSelectOp::Replace);
  }
}

void PhSceneCompositeView::deferClick(const QPointF &pressPos,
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

void PhSceneCompositeView::finishClick(const QPointF &releasePos) {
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

void PhSceneCompositeView::onAfterMouseMove() { refreshViewState(true); }

void PhSceneCompositeView::onAfterMouseRelease(
    const PhMouseButtonEvent &event) {
  if (event.button == PhMouseButtonEvent::Button::Left) {
    finishClick(QPointF(event.x, event.y));
    // It may have closed the path.
    if (_toolMode == Pen)
      runPen([](PhPenLayerComponent &, PhSceneComposite &) {});
    else if (isDrawingTool())
      takeDrawn();
    // Two clicks on a colour ask for another. Not before the button is up: a
    // window that opens under it would take the release.
    if (_toolMode == Gradient && _gradientComponent) {
      QPointer<PhSceneCompositeView> view(this);
      auto asked = std::make_shared<std::optional<PhColor>>();
      runSceneTask([tool = _gradientComponent,
                    asked](PhScene &) { *asked = tool->takeColorRequest(); },
                   [view, asked] {
                     if (view && *asked)
                       emit view->gradientColorRequested(QColor::fromRgbF(
                           (*asked)->r, (*asked)->g, (*asked)->b, (*asked)->a));
                   });
    }
  }
  refreshViewState(true);
}

void PhSceneCompositeView::onMarqueeFinished(const QRectF &rect,
                                             uint32_t modifiers) {
  _clickPending = false;
  if (!_hasSceneComposite || !_selection)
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
  QPointer<PhSceneCompositeView> view(this);
  QPointer<PhSelectionModel> selection(_selection);
  postSceneTask([view, selection, sceneId, rect, add](PhScene &scene) {
    if (scene.sceneType() != PhScene::SceneType::SceneComposite)
      return;
    auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
    std::vector<std::string> hitIds;
    for (auto *node : sceneComposite.pickLayersInRect(
             sceneComposite.viewportToWorld(static_cast<float>(rect.left()),
                                            static_cast<float>(rect.top())),
             sceneComposite.viewportToWorld(static_cast<float>(rect.right()),
                                            static_cast<float>(rect.bottom())),
             static_cast<uint32_t>(PhNodeFlag::NotSelectable)))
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
void PhSceneCompositeView::onAfterWheelScroll() { refreshViewState(true); }

void PhSceneCompositeView::onNavDragBegin() {
  auto controller = _canvasController;
  if (!controller)
    return;
  postSceneTask([controller](PhScene &) { controller->beginGesture(); });
}

void PhSceneCompositeView::onNavDrag(NavTool tool, float dx, float dy) {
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

void PhSceneCompositeView::onRuntimeChanged() {
  refreshViewState(false);
  pushSnapEnabled();
  updateRuntimeRenderRequest();
}

void PhSceneCompositeView::onObjectDirectoryChanged(
    const PhSceneObjectDirectory &directory) {
  const auto showsGradient = [](const PhSceneObjectDirectoryEntry &component) {
    const auto has = [&](const char *path) {
      const auto it = component.propertyValues.find(path);
      return it != component.propertyValues.end() && it->second.toBool();
    };
    if (!component.active)
      return false;
    if (has("hasGradient"))
      return true;
    // That of the outline of a text, where there is one.
    const auto width = component.propertyValues.find("outlineWidth");
    return has("hasOutlineGradient") &&
           width != component.propertyValues.end() &&
           width->second.toDouble() > 0.0;
  };
  bool editable = false;
  bool croppable = false;
  bool hasGradient = false;
  if (!_selectedObjectId.empty()) {
    for (const auto *component : directory.childObjects(
             _selectedObjectId, PhSceneObjectKind::Component)) {
      PhTypeInfo *type = PhTypeRegistry::findType(component->typeName);
      editable = editable || !phEditComponentFor(type).empty();
      croppable = croppable || phIsCroppableLayer(type);
      hasGradient = hasGradient || showsGradient(*component);
    }
  }
  setSelectionEditable(editable);
  setSelectionCroppable(croppable);
  setSelectionHasGradient(hasGradient);
  if (!editable && _toolMode == Edit)
    setToolMode(Select);
  if (!croppable && _toolMode == Crop)
    setToolMode(Select);
  if (!hasGradient && _toolMode == Gradient)
    setToolMode(Select);
}

void PhSceneCompositeView::mouseDoubleClickEvent(QMouseEvent *e) {
  if (e->button() != Qt::LeftButton || !_hasSceneComposite) {
    PhSceneView::mouseDoubleClickEvent(e);
    return;
  }
  e->accept();
  if (_toolMode == Pen) {
    finishPath(); // the first of the two clicks made its last point
    return;
  }
  if (isDrawingTool())
    return; // the first of them has made something
  if (_toolMode == Crop) {
    setToolMode(Select);
    return;
  }
  auto editor = _toolMode == Edit       ? _editComponent
                : _toolMode == Gradient ? modeTool()
                                        : nullptr;
  if (editor) {
    const PhVector2f mouse(static_cast<float>(e->position().x()),
                           static_cast<float>(e->position().y()));
    runSceneTask([editor, mouse](PhScene &) { editor->doubleClick(mouse); });
    update();
    return;
  }
  if (_toolMode != Select || _selectedObjectId.empty())
    return;
  // Only on the layer itself: a double-click beside it is not about it.
  const std::string sceneId = baseSceneId();
  const std::string selectedId = _selectedObjectId;
  const QPointF at = e->position();
  QPointer<PhSceneCompositeView> view(this);
  postSceneTask([view, sceneId, selectedId, at](PhScene &scene) {
    if (scene.sceneType() != PhScene::SceneType::SceneComposite)
      return;
    auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
    PhLayer *node = findLayerById(&sceneComposite, selectedId);
    const PhVector2f world = sceneComposite.viewportToWorld(
        static_cast<float>(at.x()), static_cast<float>(at.y()));
    if (!node || (!node->containsPoint(world) && !node->isShownAt(world)))
      return;
    const bool isText = node->getComponent<PhTextLayerComponent>() != nullptr;
    if (view)
      QMetaObject::invokeMethod(
          view,
          [view, sceneId, selectedId, isText] {
            if (!view || view->baseSceneId() != sceneId ||
                view->_selectedObjectId != selectedId ||
                view->_toolMode != Select)
              return;
            if (isText)
              view->beginWriting(selectedId, false);
            else if (view->_selectionCroppable)
              view->setToolMode(Crop);
          },
          Qt::QueuedConnection);
  });
}

void PhSceneCompositeView::onPreRender() {}

void PhSceneCompositeView::doRender() {}

QSGNode *PhSceneCompositeView::doUpdatePaintNode(QSGNode *oldNode) {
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

void PhSceneCompositeView::doInvalidateSceneGraph() { _sceneNode = nullptr; }

void PhSceneCompositeView::refreshViewState(bool notify) {
  if (!_hasSceneComposite)
    return;
  const std::string sceneId = baseSceneId();
  QPointer<PhSceneCompositeView> view(this);
  askScene([view, sceneId, notify](PhScene &scene) {
    if (scene.sceneType() != PhScene::SceneType::SceneComposite)
      return;
    auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
    const float zoom = sceneComposite.viewZoom();
    const QPointF offset(sceneComposite.viewOffsetX(),
                         sceneComposite.viewOffsetY());
    const bool isFitted = sceneComposite.isViewFitted();
    const PhVector2f f = sceneComposite.fittedSize();
    if (!view)
      return;
    QMetaObject::invokeMethod(
        view,
        [view, sceneId, notify, zoom, offset, isFitted, f] {
          if (!view || view->baseSceneId() != sceneId)
            return;
          const bool changed = view->_viewZoom != zoom ||
                               view->_viewOffset != offset ||
                               view->_isViewFitted != isFitted;
          view->_isViewFitted = isFitted;
          view->_fittedSize = QSizeF(f.x(), f.y());
          view->_viewZoom = zoom;
          view->_viewOffset = offset;
          if (notify || changed)
            emit view->viewChanged();
        },
        Qt::QueuedConnection);
  });
}

void PhSceneCompositeView::updateRuntimeRenderRequest() {
  if (!_hasSceneComposite)
    return;
  PhSceneRenderRequest request;
  askForScreenPixels(request);
  request.selectedObjectIds = _selectedObjectIds;
  request.editorView = true;
  setRuntimeRenderRequest(std::move(request));
}

// ---------------------------------------------------------------------------
// Drop item
// ---------------------------------------------------------------------------
std::vector<PhVector2f> PhSceneCompositeView::dropPoints(const QPointF &at,
                                                         size_t count) const {
  std::vector<PhVector2f> points;
  for (size_t i = 0; i < count; ++i) {
    const qreal step = kDropStepPx * static_cast<qreal>(i);
    const QPointF w = viewportToWorld(at + QPointF(step, step));
    points.emplace_back(static_cast<float>(w.x()), static_cast<float>(w.y()));
  }
  return points;
}

void PhSceneCompositeView::dropItem(const QString &dragged, qreal vpX,
                                    qreal vpY) {
  if (!_hasSceneComposite)
    return;
  // A part of the library is another thing once it is the project's, and so is
  // not what a preview shows.
  const QString descriptor = PhDragItem::brought(dragged);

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
  auto made = std::make_shared<std::vector<std::unique_ptr<PhLayer>>>();
  if (holderIds.empty()) {
    auto &drops = PhEditor::engine().getSubsystem<PhDropServer>();
    for (const PhDragItem &item : PhDragItem::parseAll(descriptor))
      if (auto outcome =
              drops.resolve(PhDropTarget::SceneComposite, item.toPayload());
          outcome.node2d)
        made->push_back(std::move(outcome.node2d));
    if (made->empty())
      return;
  }
  insertAt(std::move(made), std::move(holderIds), QPointF(vpX, vpY));
}

void PhSceneCompositeView::addObjectAt(const QString &presetId,
                                       const QPointF &at,
                                       const std::string &parentId) {
  if (!_hasSceneComposite)
    return;
  auto node = presetId.isEmpty()
                  ? std::make_unique<PhLayer>("Node")
                  : phMakePresetNode<PhLayer>(presetId.toStdString());
  if (!node)
    return;
  auto made = std::make_shared<std::vector<std::unique_ptr<PhLayer>>>();
  made->push_back(std::move(node));
  insertAt(std::move(made), {}, at, parentId);
}

void PhSceneCompositeView::pickForContextMenu(const QPointF &at) {
  const std::string sceneId = baseSceneId();
  QPointer<PhSceneCompositeView> view(this);
  // What a left click there would select.
  postSceneTask([view, sceneId, at](PhScene &scene) {
    ContextTarget target;
    if (scene.sceneType() == PhScene::SceneType::SceneComposite) {
      auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
      if (PhLayer *hit = sceneComposite.pickLayer(
              sceneComposite.viewportToWorld(static_cast<float>(at.x()),
                                             static_cast<float>(at.y())),
              static_cast<uint32_t>(PhNodeFlag::NotSelectable)))
        target = {hit->id(), hit->name()};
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

void PhSceneCompositeView::insertAt(
    std::shared_ptr<std::vector<std::unique_ptr<PhLayer>>> made,
    std::vector<std::string> holderIds, const QPointF &at,
    std::string parentId) {
  const auto points =
      dropPoints(at, holderIds.empty() ? made->size() : holderIds.size());

  auto *cs = PhEditor::engine().findSubsystem<PhCommandServer>();
  const std::string sceneId = baseSceneId();
  QPointer<PhSceneCompositeView> view(this);
  QPointer<PhSelectionModel> selection(_selection);

  // New nodes go last among the target's children (in front), in the order
  // they were dragged, each where dropParent puts it and positioned in that
  // parent's frame.
  auto insertedIds = std::make_shared<std::vector<std::string>>();
  runSceneTask(
      [cs, made, holderIds, points, parentId, insertedIds](PhScene &scene) {
        if (scene.sceneType() != PhScene::SceneType::SceneComposite)
          return;
        auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
        if (!sceneComposite.rootLayer())
          return;
        std::vector<std::unique_ptr<PhLayer>> nodes;
        if (!holderIds.empty()) {
          // Out of the preview: one item to a holder, in dragged order.
          for (const std::string &id : holderIds) {
            PhLayer *holder = findLayerById(&scene, id);
            PhLayer *item = holder && holder->childCount() > 0
                                ? holder->getChild(0)
                                : nullptr;
            nodes.push_back(item ? holder->takeChild(item) : nullptr);
            deleteNode(holder);
          }
        } else {
          nodes = std::move(*made);
        }

        PhCommandGroupScope group(cs, nodes.size(), "Add Items");
        for (size_t i = 0; i < nodes.size() && i < points.size(); ++i) {
          if (!nodes[i])
            continue;
          PhLayer *inserted = nodes[i].get();
          PhLayer *parent = findLayerById(&scene, parentId);
          if (!parent)
            parent = dropParent(sceneComposite, *inserted, points[i]);
          placeUnder(*inserted, *parent, points[i]);
          // Named apart from what is there, as the outliner names what it adds.
          inserted->setName(phUniqueChildName(parent, inserted->name()));
          insertedIds->push_back(inserted->id());
          const std::string name = inserted->name();
          if (cs)
            cs->execute(std::make_unique<PhInsertNodeCommand>(
                parent, std::move(nodes[i]), "Add " + name));
          else
            parent->addChild(std::move(nodes[i]));
          if (scene.sceneState() == PhScene::SceneState::Running)
            inserted->startNode();
        }
      },
      // After the publish: the outliner and the panel read the directory.
      [view, selection, sceneId, insertedIds] {
        if (!view || view->baseSceneId() != sceneId || insertedIds->empty())
          return;
        if (selection)
          selection->pick(PhSelectionModel::Kind::Node, sceneId, *insertedIds,
                          PhSelectOp::Replace);
        else
          view->setSelectedNodeId(insertedIds->front());
        view->update();
      });
}

void PhSceneCompositeView::beginDropPreview(const QString &descriptor,
                                            qreal vpX, qreal vpY) {
  endDropPreview();
  if (!_hasSceneComposite)
    return;
  auto &drops = PhEditor::engine().getSubsystem<PhDropServer>();

  // An editor-only holder for each item, the node the drop would insert under
  // it: the items of a set can land in different canvases, and each holder
  // goes into the one its item is over.
  auto holders = std::make_shared<std::vector<std::unique_ptr<PhLayer>>>();
  std::vector<std::string> ids;
  for (const PhDragItem &item : PhDragItem::parseAll(descriptor))
    if (auto outcome =
            drops.resolve(PhDropTarget::SceneComposite, item.toPayload());
        outcome.node2d) {
      auto holder = std::make_unique<PhLayer>(kDropPreviewName);
      holder->setFlags(kDropPreviewFlags);
      holder->addChild(std::move(outcome.node2d));
      ids.push_back(holder->id());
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
  QPointer<PhSceneCompositeView> view(this);
  runSceneTask(
      [holders,
       points = dropPoints(_dropPreviewPos, holders->size())](PhScene &scene) {
        if (scene.sceneType() != PhScene::SceneType::SceneComposite)
          return;
        auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
        if (!sceneComposite.rootLayer())
          return;
        // One preview at a time: any left behind (a drag that ended where
        // nothing heard of it) goes first.
        std::vector<PhLayer *> parents{sceneComposite.rootLayer()};
        for (auto *canvas : sceneComposite.canvases())
          parents.push_back(canvas);
        for (auto *parent : parents)
          for (size_t i = parent->childCount(); i-- > 0;)
            if (PhLayer *stale = parent->getChild(i);
                stale->name() == kDropPreviewName &&
                stale->flags() == kDropPreviewFlags)
              deleteNode(stale);

        for (size_t i = 0; i < holders->size() && i < points.size(); ++i) {
          PhLayer *item = (*holders)[i]->getChild(0);
          PhLayer *holder = dropParent(sceneComposite, *item, points[i])
                                ->addChild(std::move((*holders)[i]));
          placeUnder(*item, *holder, points[i]);
        }
      },
      [view] {
        if (view)
          view->dropPreviewMoveLanded();
      });
}

void PhSceneCompositeView::sendDropPreviewMove() {
  QPointer<PhSceneCompositeView> view(this);
  runSceneTask(
      [ids = _dropPreviewHolderIds,
       points = dropPoints(_dropPreviewPos, _dropPreviewHolderIds.size())](
          PhScene &scene) {
        if (scene.sceneType() != PhScene::SceneType::SceneComposite)
          return;
        auto &sceneComposite = static_cast<PhSceneComposite &>(scene);
        for (size_t i = 0; i < ids.size() && i < points.size(); ++i) {
          PhLayer *holder = findLayerById(&scene, ids[i]);
          if (!holder || holder->childCount() == 0)
            continue;
          PhLayer *item = holder->getChild(0);
          // Over another canvas now: into that one, as the drop would be.
          PhLayer *parent = dropParent(sceneComposite, *item, points[i]);
          if (holder->parent() != parent)
            holder->moveTo(*parent);
          placeUnder(*item, *holder, points[i]);
        }
      },
      [view] {
        if (view)
          view->dropPreviewMoveLanded();
      });
}

void PhSceneCompositeView::endDropPreview() {
  if (_dropPreviewId.empty())
    return;
  auto ids = std::exchange(_dropPreviewHolderIds, {});
  _dropPreviewId.clear();
  _dropPreviewDescriptor.clear();
  _dropPreviewMovePending = false;
  postSceneTask([ids](PhScene &scene) {
    for (const std::string &id : ids)
      deleteNode(findLayerById(&scene, id));
  });
  update();
}

static void registerQmlTypes_PhSceneCompositeView() {
  qmlRegisterType<PhSceneCompositeView>("Phantom", 1, 0,
                                        "PhSceneCompositeView");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhSceneCompositeView)
