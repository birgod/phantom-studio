#include "PhScene3dView.hpp"
#include "PhDragItem.hpp"
#include "PhViewportSettings.hpp"
#include <PhCameraComponent3d.hpp>
#include <PhCommandServer.hpp>
#include <PhEngine.hpp>
#include <PhImage.hpp>
#include <PhNode3d.hpp>
#include <PhScene3d.hpp>
#include <PhSceneEdits.hpp>
#include <PhSettingsServer.hpp>
#include <QColor>
#include <QCoreApplication>
#include <QImage>
#include <QMouseEvent>
#include <QPointer>
#include <QQmlEngine>
#include <QQuickWindow>
#include <utility>
#include <vector>

namespace {
PhNode3d *findNode3dById(PhScene *scene, const std::string &id) {
  if (!scene || scene->getSceneType() != PhScene::SceneType::Scene3D ||
      id.empty())
    return nullptr;
  return dynamic_cast<PhNode3d *>(scene->findObjectById(id));
}

// The later items of a set dropped at once are aimed a step down-right of the
// cursor, so they do not land in one heap.
constexpr float kDropStepPx = 24.0f;

// The drop preview: shown in the editor's view and nowhere else (EditorOnly),
// kept out of the outliner, the file and the modified check, and never a
// surface for its own placement (NotSelectable, see placementPoint).
constexpr const char *kDropPreviewName = "DropPreview";
constexpr uint32_t kDropPreviewFlags =
    static_cast<uint32_t>(PhNodeFlag::EditorOnly) |
    static_cast<uint32_t>(PhNodeFlag::HiddenInHierarchy) |
    static_cast<uint32_t>(PhNodeFlag::NotSerializable) |
    static_cast<uint32_t>(PhNodeFlag::NotSelectable);

// Where `count` items aimed from viewport point `at` land in the scene. Run on
// the scene thread. Empty when the view's camera is not there.
struct DropAim {
  std::string cameraNodeId;
  std::shared_ptr<PhCameraControllerComponent3d> controller;
  uint32_t width = 0;
  uint32_t height = 0;
};

std::vector<PhVector3f> dropPoints(PhScene3d &scene, const DropAim &aim,
                                   const QPointF &at, size_t count) {
  auto *cameraNode = findNode3dById(&scene, aim.cameraNodeId);
  auto *camera =
      cameraNode ? cameraNode->getComponent<PhCameraComponent3d>() : nullptr;
  if (!camera)
    return {};
  // Off every surface and the ground, an item goes as far out as the camera's
  // pivot: where the view is looking.
  const PhVector3f eye = cameraNode->transform().position();
  const float reach =
      aim.controller ? (aim.controller->getTarget() - eye).norm() : 0.0f;
  std::vector<PhVector3f> points;
  for (size_t i = 0; i < count; ++i) {
    const float step = kDropStepPx * static_cast<float>(i);
    points.push_back(scene.placementPoint(
        static_cast<float>(at.x()) + step, static_cast<float>(at.y()) + step,
        *camera, aim.width, aim.height, reach > 1e-3f ? reach : 5.0f,
        static_cast<uint32_t>(PhNodeFlag::NotSelectable)));
  }
  return points;
}

// Put `node` at world point `w`, under `parent` (which it need not be in yet).
void placeUnder(PhNode3d &node, const PhNode3d &parent, const PhVector3f &w) {
  const auto local =
      parent.getWorldMatrix().inverse() * PhVector4f(w.x(), w.y(), w.z(), 1.0f);
  node.transform().setPosition(PhVector3f(local(0), local(1), local(2)));
}

void deleteNode(PhNode3d *node) {
  if (!node)
    return;
  if (auto *parent = node->getParent())
    parent->removeChild(node);
  delete node;
}
} // namespace

// ---------------------------------------------------------------------------
// PhScene3dView
// ---------------------------------------------------------------------------
PhScene3dView::PhScene3dView(QQuickItem *parent) : PhSceneView(parent) {
  // Navigation preferences take effect while the viewport is open, like every
  // other setting.
  if (auto *settings = PhEngine::getInstance().getSubsystem<PhSettingsServer>())
    _settingsCallback = settings->addChangedCallback(
        [this](PhTypeInfo *type, const std::string &) {
          if (type == PhTypeRegistry::getType<PhViewportSettings>())
            applyViewportSettings();
        });
}

PhScene3dView::~PhScene3dView() {
  if (auto *settings = PhEngine::getInstance().getSubsystem<PhSettingsServer>())
    settings->removeChangedCallback(_settingsCallback);
}

void PhScene3dView::setSceneId(std::string sceneId) {
  const bool hasScene3d = !sceneId.empty();
  if (_hasScene3d != hasScene3d || baseSceneId() != sceneId) {
    // Taken out of the scene it is in, before the view leaves it.
    endDropPreview();
    _selectedObjectIds.clear();
    setSelectedNodeId({});
    setCameraNodeId({});
    _cameraStateValid = false;
  }
  _hasScene3d = hasScene3d;
  PhSceneView::setSceneId(std::move(sceneId));
  updateRuntimeRenderRequest();
}

void PhScene3dView::clearScene() { setSceneId({}); }

void PhScene3dView::setCameraNodeId(std::string objectId) {
  if (_cameraNodeId == objectId)
    return;

  if (!_cameraNodeId.empty() && _cameraComponent) {
    auto controller = _cameraComponent;
    const std::string cameraNodeId = _cameraNodeId;
    runSceneTask([controller, cameraNodeId](PhScene &scene) {
      if (auto *cameraNode = findNode3dById(&scene, cameraNodeId))
        cameraNode->detachComponent(controller.get());
    });
  }

  _cameraNodeId = std::move(objectId);
  _cameraComponentId.clear();
  // A camera node is created perspective; keep the toolbar's mirror honest.
  if (_orthographic) {
    _orthographic = false;
    emit projectionChanged();
  }

  if (!_cameraNodeId.empty()) {
    if (!_cameraComponent)
      _cameraComponent = std::make_shared<PhCameraControllerComponent3d>();
    applyViewportSettings();
    auto controller = _cameraComponent;
    const std::string sceneId = baseSceneId();
    QPointer<PhScene3dView> view(this);
    const std::string cameraNodeId = _cameraNodeId;
    const uint32_t viewportWidth = static_cast<uint32_t>(width());
    const uint32_t viewportHeight = static_cast<uint32_t>(height());
    runSceneTask([view, controller, sceneId, cameraNodeId, viewportWidth,
                  viewportHeight](PhScene &scene) {
      auto *cameraNode = findNode3dById(&scene, cameraNodeId);
      if (!cameraNode)
        return;
      cameraNode->addComponent(controller);
      controller->onEvent(PhViewportResizeEvent{.width = viewportWidth,
                                                .height = viewportHeight});
      std::string cameraComponentId;
      if (auto *camera = cameraNode->getComponent<PhCameraComponent3d>())
        cameraComponentId = camera->getId();
      if (view)
        QMetaObject::invokeMethod(
            view,
            [view, sceneId, cameraNodeId, cameraComponentId] {
              if (!view || view->baseSceneId() != sceneId ||
                  view->_cameraNodeId != cameraNodeId)
                return;
              view->_cameraComponentId = cameraComponentId;
              view->updateRuntimeRenderRequest();
            },
            Qt::QueuedConnection);
    });
  }

  if (_gizmoComponent) {
    auto gizmo = _gizmoComponent;
    const std::string cameraNodeId = _cameraNodeId;
    const uint32_t viewportWidth = static_cast<uint32_t>(width());
    const uint32_t viewportHeight = static_cast<uint32_t>(height());
    runSceneTask(
        [gizmo, cameraNodeId, viewportWidth, viewportHeight](PhScene &scene) {
          auto *cameraNode = findNode3dById(&scene, cameraNodeId);
          auto *camera = cameraNode
                             ? cameraNode->getComponent<PhCameraComponent3d>()
                             : nullptr;
          gizmo->setView(camera, viewportWidth, viewportHeight);
        });
  }
  updateRuntimeRenderRequest();
}

void PhScene3dView::setTargetPosition(const PhVector3f &pos) {
  auto controller = _cameraComponent;
  postSceneTask([controller, pos](PhScene &) {
    if (controller)
      controller->setTarget(pos);
  });
}

void PhScene3dView::applyCameraState(const PhVector3f &position,
                                     const PhVector3f &target) {
  // Cache immediately so a persist that races ahead of the scene task still
  // sees the intended values.
  _cameraStatePos = position;
  _cameraStateTarget = target;
  _cameraStateValid = true;

  if (_cameraNodeId.empty())
    return;
  auto controller = _cameraComponent;
  const std::string cameraNodeId = _cameraNodeId;
  postSceneTask([controller, cameraNodeId, position, target](PhScene &scene) {
    auto *cameraNode = findNode3dById(&scene, cameraNodeId);
    if (!cameraNode)
      return;
    cameraNode->transform().setPosition(position);
    cameraNode->transform().lookAt(target);
    if (controller)
      controller->setTarget(target);
  });
  updateRuntimeRenderRequest();
  update();
}

void PhScene3dView::captureCameraState() {
  if (!_hasScene3d || _cameraNodeId.empty() || !_cameraComponent)
    return;
  auto controller = _cameraComponent;
  const std::string cameraNodeId = _cameraNodeId;
  QPointer<PhScene3dView> view(this);
  postSceneTask([view, controller, cameraNodeId](PhScene &scene) {
    auto *cameraNode = findNode3dById(&scene, cameraNodeId);
    if (!cameraNode || !controller)
      return;
    const PhVector3f pos = cameraNode->transform().position();
    const PhVector3f target = controller->getTarget();
    const PhQuaternionf rot = cameraNode->transform().rotation();
    // The controller can flip projection on its own (auto perspective), so read
    // it back to keep the toolbar mirror honest.
    const bool ortho = controller->getProjectionType() ==
                       PhCameraComponent3d::ProjectionType::Orthographic;
    if (!view)
      return;
    QMetaObject::invokeMethod(
        view,
        [view, pos, target, rot, ortho] {
          if (!view)
            return;
          view->_cameraStatePos = pos;
          view->_cameraStateTarget = target;
          view->_cameraStateRot = rot;
          view->_cameraStateValid = true;
          if (view->_orthographic != ortho) {
            view->_orthographic = ortho;
            emit view->projectionChanged();
          }
          emit view->cameraStateChanged();
        },
        Qt::QueuedConnection);
  });
}

void PhScene3dView::setSelectedNodeId(std::string objectId) {
  if (_selectedObjectId == objectId)
    return;

  if (_gizmoComponent && _hasScene3d) {
    auto gizmo = _gizmoComponent;
    const std::string selectedId = _selectedObjectId;
    runSceneTask([gizmo, selectedId](PhScene &scene) {
      if (scene.getSceneType() != PhScene::SceneType::Scene3D)
        return;
      auto &scene3d = static_cast<PhScene3d &>(scene);
      scene3d.removePriorityEventHandler(gizmo.get());
      if (auto *selected = findNode3dById(&scene3d, selectedId))
        selected->detachComponent(gizmo.get());
    });
  }

  _selectedObjectId = std::move(objectId);

  if (!_selectedObjectId.empty() && _hasScene3d) {
    if (!_gizmoComponent)
      _gizmoComponent = std::make_shared<PhTransformGizmoComponent3d>();
    auto gizmo = _gizmoComponent;
    const std::string selectedId = _selectedObjectId;
    const std::string cameraNodeId = _cameraNodeId;
    const uint32_t viewportWidth = static_cast<uint32_t>(width());
    const uint32_t viewportHeight = static_cast<uint32_t>(height());
    const auto mode = static_cast<PhTransformGizmoMode>(_gizmoMode);
    runSceneTask([gizmo, selectedId, cameraNodeId, viewportWidth,
                  viewportHeight, mode](PhScene &scene) {
      if (scene.getSceneType() != PhScene::SceneType::Scene3D)
        return;
      auto &scene3d = static_cast<PhScene3d &>(scene);
      if (auto *selected = findNode3dById(&scene3d, selectedId))
        selected->addComponent(gizmo);
      gizmo->setMode(mode);
      auto *cameraNode = findNode3dById(&scene3d, cameraNodeId);
      auto *camera = cameraNode
                         ? cameraNode->getComponent<PhCameraComponent3d>()
                         : nullptr;
      gizmo->setView(camera, viewportWidth, viewportHeight);
      scene3d.addPriorityEventHandler(gizmo.get());
    });
  }
  updateRuntimeRenderRequest();
  update();
}

void PhScene3dView::reflectSelection(
    const PhSelectionModel::Selection &selection) {
  const bool ours = selection.kind == PhSelectionModel::Kind::Node3d &&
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

void PhScene3dView::dropItem(const QString &descriptor, qreal vpX, qreal vpY) {
  if (!_hasScene3d || _cameraNodeId.empty())
    return;
  // A preview up for this drag is what lands, where it was shown; without
  // one the items are made now.
  std::string previewId;
  if (!_dropPreviewId.empty() && _dropPreviewDescriptor == descriptor) {
    previewId = std::exchange(_dropPreviewId, {});
    _dropPreviewDescriptor.clear();
    _dropPreviewMovePending = false;
  } else {
    endDropPreview();
  }
  auto made = std::make_shared<std::vector<std::unique_ptr<PhNode3d>>>();
  if (previewId.empty()) {
    auto *drops = PhEngine::getInstance().getSubsystem<PhDropServer>();
    if (!drops)
      return;
    for (const PhDragItem &item : PhDragItem::parseAll(descriptor))
      if (auto outcome =
              drops->resolve(PhDropTarget::Scene3d, item.toPayload());
          outcome.node3d)
        made->push_back(std::move(outcome.node3d));
    if (made->empty())
      return;
  }

  auto *cs = PhEngine::getInstance().getSubsystem<PhCommandServer>();
  const std::string sceneId = baseSceneId();
  const DropAim aim{_cameraNodeId, _cameraComponent,
                    static_cast<uint32_t>(width()),
                    static_cast<uint32_t>(height())};
  const QPointF at(vpX, vpY);
  QPointer<PhScene3dView> view(this);
  QPointer<PhSelectionModel> selection(_selection);
  auto insertedIds = std::make_shared<std::vector<std::string>>();
  runSceneTask(
      [cs, made, previewId, aim, at, insertedIds](PhScene &scene) {
        if (scene.getSceneType() != PhScene::SceneType::Scene3D)
          return;
        auto &scene3d = static_cast<PhScene3d &>(scene);
        auto *root = scene3d.getRootNode();
        if (!root)
          return;
        std::vector<std::unique_ptr<PhNode3d>> nodes;
        if (!previewId.empty()) {
          auto *preview = findNode3dById(&scene3d, previewId);
          if (!preview)
            return;
          while (preview->getChildCount() > 0) {
            PhNode3d *child = preview->getChild(0);
            preview->removeChild(child);
            nodes.emplace_back(child);
          }
          deleteNode(preview);
        } else {
          nodes = std::move(*made);
        }
        // All aimed before any goes in, or the second would land on the first.
        const auto points = dropPoints(scene3d, aim, at, nodes.size());
        if (points.size() != nodes.size())
          return;

        PhCommandGroupScope group(cs, nodes.size(), "Add Items");
        // Each goes in at the top of the root, as a drop on the scene's
        // outliner row does; the last first, so they read in dragged order.
        for (size_t i = nodes.size(); i-- > 0;) {
          placeUnder(*nodes[i], *root, points[i]);
          const std::string id =
              phInsertDroppedNode3d(scene, cs, std::move(nodes[i]), {}, 0);
          if (!id.empty())
            insertedIds->insert(insertedIds->begin(), id);
        }
      },
      // After the publish: the outliner and the panel read the directory.
      [view, selection, sceneId, insertedIds] {
        if (!view || view->baseSceneId() != sceneId || insertedIds->empty())
          return;
        if (selection)
          selection->pick(PhSelectionModel::Kind::Node3d, sceneId, *insertedIds,
                          PhSelectOp::Replace);
        view->update();
      });
}

void PhScene3dView::beginDropPreview(const QString &descriptor, qreal vpX,
                                     qreal vpY) {
  endDropPreview();
  if (!_hasScene3d || _cameraNodeId.empty())
    return;
  auto *drops = PhEngine::getInstance().getSubsystem<PhDropServer>();
  if (!drops)
    return;

  // One editor-only holder for the whole set; the items under it are the
  // nodes the drop would insert, made the same way.
  auto preview = std::make_unique<PhNode3d>(kDropPreviewName);
  preview->setFlags(kDropPreviewFlags);
  for (const PhDragItem &item : PhDragItem::parseAll(descriptor))
    if (auto outcome = drops->resolve(PhDropTarget::Scene3d, item.toPayload());
        outcome.node3d)
      preview->addChild(outcome.node3d.release());
  if (preview->getChildCount() == 0)
    return;

  _dropPreviewId = preview->getId();
  _dropPreviewDescriptor = descriptor;
  _dropPreviewPos = QPointF(vpX, vpY);
  _dropPreviewMovePending = false;
  _dropPreviewMoveInFlight = true;
  const DropAim aim{_cameraNodeId, _cameraComponent,
                    static_cast<uint32_t>(width()),
                    static_cast<uint32_t>(height())};
  auto box = std::make_shared<std::unique_ptr<PhNode3d>>(std::move(preview));
  QPointer<PhScene3dView> view(this);
  // runSceneTask's result says whether the task already ran, not whether it
  // was sent: a threaded runtime runs it later and answers false.
  runSceneTask(
      [box, aim, at = _dropPreviewPos](PhScene &scene) {
        if (scene.getSceneType() != PhScene::SceneType::Scene3D || !*box)
          return;
        auto &scene3d = static_cast<PhScene3d &>(scene);
        auto *root = scene3d.getRootNode();
        if (!root)
          return;
        // One preview at a time: any left behind (a drag that ended where
        // nothing heard of it) goes first.
        for (size_t i = root->getChildCount(); i-- > 0;)
          if (PhNode3d *stale = root->getChild(i);
              stale->getName() == kDropPreviewName &&
              stale->getFlags() == kDropPreviewFlags)
            deleteNode(stale);
        PhNode3d *holder = box->release();
        root->addChild(holder);
        const auto points =
            dropPoints(scene3d, aim, at, holder->getChildCount());
        for (size_t i = 0; i < points.size(); ++i)
          placeUnder(*holder->getChild(i), *holder, points[i]);
      },
      [view] {
        if (!view)
          return;
        view->_dropPreviewMoveInFlight = false;
        if (view->_dropPreviewMovePending)
          view->sendDropPreviewMove();
        view->update();
      });
}

void PhScene3dView::moveDropPreview(qreal vpX, qreal vpY) {
  if (_dropPreviewId.empty())
    return;
  _dropPreviewPos = QPointF(vpX, vpY);
  // The drag moves far faster than the scene steps: keep the newest position
  // and send it when the one in flight has landed.
  if (_dropPreviewMoveInFlight) {
    _dropPreviewMovePending = true;
    return;
  }
  sendDropPreviewMove();
}

void PhScene3dView::sendDropPreviewMove() {
  if (_dropPreviewId.empty())
    return;
  _dropPreviewMoveInFlight = true;
  _dropPreviewMovePending = false;
  const DropAim aim{_cameraNodeId, _cameraComponent,
                    static_cast<uint32_t>(width()),
                    static_cast<uint32_t>(height())};
  QPointer<PhScene3dView> view(this);
  runSceneTask(
      [id = _dropPreviewId, aim, at = _dropPreviewPos](PhScene &scene) {
        if (scene.getSceneType() != PhScene::SceneType::Scene3D)
          return;
        auto &scene3d = static_cast<PhScene3d &>(scene);
        auto *holder = findNode3dById(&scene3d, id);
        if (!holder)
          return;
        const auto points =
            dropPoints(scene3d, aim, at, holder->getChildCount());
        for (size_t i = 0; i < points.size(); ++i)
          placeUnder(*holder->getChild(i), *holder, points[i]);
      },
      [view] {
        if (!view)
          return;
        view->_dropPreviewMoveInFlight = false;
        if (view->_dropPreviewMovePending)
          view->sendDropPreviewMove();
        view->update();
      });
}

void PhScene3dView::endDropPreview() {
  if (_dropPreviewId.empty())
    return;
  const std::string id = std::exchange(_dropPreviewId, {});
  _dropPreviewDescriptor.clear();
  _dropPreviewMovePending = false;
  postSceneTask(
      [id](PhScene &scene) { deleteNode(findNode3dById(&scene, id)); });
  update();
}

int PhScene3dView::gizmoMode() const { return _gizmoMode; }

void PhScene3dView::setGizmoMode(int mode) {
  if (_gizmoMode == mode)
    return;
  _gizmoMode = mode;
  auto m = static_cast<PhTransformGizmoMode>(mode);
  auto gizmo = _gizmoComponent;
  postSceneTask([gizmo, m](PhScene &) {
    if (gizmo)
      gizmo->setMode(m);
  });
  emit gizmoModeChanged();
  updateRuntimeRenderRequest();
  update();
}

void PhScene3dView::setOrthographic(bool orthographic) {
  if (_orthographic == orthographic)
    return;
  _orthographic = orthographic;
  auto controller = _cameraComponent;
  const auto type = orthographic
                        ? PhCameraComponent3d::ProjectionType::Orthographic
                        : PhCameraComponent3d::ProjectionType::Perspective;
  postSceneTask([controller, type](PhScene &) {
    if (controller)
      controller->setProjectionType(type);
  });
  emit projectionChanged();
  // The session only persists a 3D view once its camera state is valid, so make
  // sure a bare projection toggle (no orbiting) still gets saved.
  captureCameraState();
  updateRuntimeRenderRequest();
  update();
}

void PhScene3dView::setViewPreset(int preset) {
  if (_cameraNodeId.empty() || !_cameraComponent)
    return;
  auto controller = _cameraComponent;
  const auto value =
      static_cast<PhCameraControllerComponent3d::ViewPreset>(preset);
  postSceneTask([controller, value](PhScene &) {
    if (controller)
      controller->setViewPreset(value);
  });
  // The preset moved the camera, so refresh the cached state the session
  // persists (and let the outliner/gizmo redraw against the new view).
  captureCameraState();
  updateRuntimeRenderRequest();
  update();
}

QVariantList PhScene3dView::navGizmoAxes() const {
  // Axis metadata: world direction, screen-facing color, label, and the view
  // preset a click should snap to. Order pairs each positive axis with its
  // negative so the QML side can render filled/hollow balls consistently.
  struct AxisDef {
    PhVector3f dir;
    const char *label;
    QColor color;
    ViewPreset preset;
    bool positive;
  };
  static const AxisDef defs[6] = {
      {{1, 0, 0}, "X", QColor(0xE0, 0x50, 0x50), Right, true},
      {{-1, 0, 0}, "", QColor(0xE0, 0x50, 0x50), Left, false},
      {{0, 1, 0}, "Y", QColor(0x60, 0xC0, 0x50), Top, true},
      {{0, -1, 0}, "", QColor(0x60, 0xC0, 0x50), Bottom, false},
      {{0, 0, 1}, "Z", QColor(0x50, 0x80, 0xE0), Back, true},
      {{0, 0, -1}, "", QColor(0x50, 0x80, 0xE0), Front, false},
  };

  // World axis in camera space: x = screen right, y = screen up, z = into the
  // screen (the camera looks along its local +Z). Rotating by the inverse of
  // the camera orientation maps world into that frame.
  const PhQuaternionf invRot = _cameraStateRot.inverse();

  QVariantList out;
  for (const auto &d : defs) {
    const PhVector3f v = invRot * d.dir;
    QVariantMap m;
    m["label"] = QString::fromUtf8(d.label);
    m["color"] = d.color;
    m["nx"] = v.x();
    m["ny"] = v.y();
    m["depth"] = v.z();
    m["positive"] = d.positive;
    m["preset"] = static_cast<int>(d.preset);
    out.append(m);
  }
  return out;
}

void PhScene3dView::beginCameraGesture() {
  auto controller = _cameraComponent;
  if (!controller)
    return;
  postSceneTask([controller](PhScene &) { controller->beginGesture(); });
}

void PhScene3dView::beginNavOrbit() { beginCameraGesture(); }

void PhScene3dView::navOrbit(qreal dxPixels, qreal dyPixels) {
  auto controller = _cameraComponent;
  if (!controller)
    return;
  const float dx = static_cast<float>(dxPixels);
  const float dy = static_cast<float>(dyPixels);
  postSceneTask(
      [controller, dx, dy](PhScene &) { controller->orbitBy(dx, dy); });
  captureCameraState();
  updateRuntimeRenderRequest();
  update();
}

void PhScene3dView::orbitStep(qreal yawDegrees, qreal pitchDegrees) {
  auto controller = _cameraComponent;
  if (!controller)
    return;
  const float yaw = static_cast<float>(yawDegrees);
  const float pitch = static_cast<float>(pitchDegrees);
  postSceneTask([controller, yaw, pitch](PhScene &) {
    controller->orbitStep(yaw, pitch);
  });
  captureCameraState();
  updateRuntimeRenderRequest();
  update();
}

// ---------------------------------------------------------------------------
// PhSceneView virtual hooks
// ---------------------------------------------------------------------------
void PhScene3dView::onViewportResized(uint32_t w, uint32_t h) {
  if (!_hasScene3d)
    return;
  auto gizmo = _gizmoComponent;
  const std::string cameraNodeId = _cameraNodeId;
  postSceneTask([gizmo, cameraNodeId, w, h](PhScene &scene) {
    scene.dispatchEvent(PhViewportResizeEvent{.width = w, .height = h});
    auto *cameraNode = findNode3dById(&scene, cameraNodeId);
    auto *camera =
        cameraNode ? cameraNode->getComponent<PhCameraComponent3d>() : nullptr;
    if (gizmo)
      gizmo->setView(camera, w, h);
  });
  updateRuntimeRenderRequest();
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
  const std::string sceneId = baseSceneId();
  QPointer<PhScene3dView> view(this);
  postSceneTask([view, gizmo, sceneId](PhScene &) {
    const PhCursorShape cursor =
        gizmo ? gizmo->desiredCursor() : PhCursorShape::Default;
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

void PhScene3dView::onAfterMousePress(const PhMouseButtonEvent &event,
                                      bool consumed) {
  // Arm a pick only when the gizmo didn't grab the press and no camera-control
  // modifier is held (Shift pans, Alt orbits).
  _pressForSelect = !consumed &&
                    event.button == PhMouseButtonEvent::Button::Left &&
                    !(event.modifiers & (PhModShift | PhModAlt));
  if (_pressForSelect) {
    _pressPos = QPointF(event.x, event.y);
    armMarquee(_pressPos);
  }

  // A middle-button press, or a Shift/Alt+left one, starts a camera orbit/pan;
  // track it so the nav gizmo orientation can be refreshed as the view moves.
  _cameraDragging =
      !consumed && (event.button == PhMouseButtonEvent::Button::Middle ||
                    (event.button == PhMouseButtonEvent::Button::Left &&
                     (event.modifiers & (PhModShift | PhModAlt))));
}

void PhScene3dView::onAfterMouseMove() {
  // Keep the nav gizmo tracking the camera during an orbit/pan drag. The
  // capture round-trips through the scene thread, so the gizmo trails by about
  // a frame — imperceptible in practice.
  if (_cameraDragging)
    captureCameraState();
}

void PhScene3dView::onAfterMouseRelease(const PhMouseButtonEvent &event) {
  // Any orbit/pan drag ends here; snapshot the camera so the view persists.
  _cameraDragging = false;
  captureCameraState();

  if (!_pressForSelect || event.button != PhMouseButtonEvent::Button::Left)
    return;
  _pressForSelect = false;
  if (!_hasScene3d || !_selection)
    return;

  // Only a click (not an orbit drag) selects.
  const QPointF releasePos(event.x, event.y);
  const QPointF d = releasePos - _pressPos;
  if (qAbs(d.x()) + qAbs(d.y()) > kClickTravel)
    return;

  if (_cameraNodeId.empty())
    return;
  const std::string cameraNodeId = _cameraNodeId;
  const uint32_t viewportWidth = static_cast<uint32_t>(width());
  const uint32_t viewportHeight = static_cast<uint32_t>(height());
  const std::string sceneId = baseSceneId();
  const bool toggle = (event.modifiers & PhModCtrl) != 0;
  QPointer<PhScene3dView> view(this);
  QPointer<PhSelectionModel> selection(_selection);
  postSceneTask([view, selection, cameraNodeId, sceneId, x = event.x,
                 y = event.y, viewportWidth, viewportHeight,
                 toggle](PhScene &scene) {
    if (scene.getSceneType() != PhScene::SceneType::Scene3D)
      return;
    auto *cameraNode = findNode3dById(&scene, cameraNodeId);
    auto *cameraPtr =
        cameraNode ? cameraNode->getComponent<PhCameraComponent3d>() : nullptr;
    if (!cameraPtr)
      return;
    auto &scene3d = static_cast<PhScene3d &>(scene);
    PhNode3d *hit =
        scene3d.pickNode(x, y, *cameraPtr, viewportWidth, viewportHeight,
                         static_cast<uint32_t>(PhNodeFlag::NotSelectable));
    std::vector<std::string> hitIds;
    if (hit)
      hitIds.push_back(hit->getId());
    if (view && selection)
      QMetaObject::invokeMethod(
          view,
          [view, selection, sceneId, hitIds, toggle] {
            if (!view || view->baseSceneId() != sceneId || !selection)
              return;
            // Ctrl adds or removes what is under the cursor; a plain click
            // makes it the selection, or the scene on empty space.
            selection->pick(PhSelectionModel::Kind::Node3d, sceneId, hitIds,
                            toggle ? PhSelectOp::Toggle : PhSelectOp::Replace);
          },
          Qt::QueuedConnection);
  });
}

void PhScene3dView::onMarqueeFinished(const QRectF &rect, uint32_t modifiers) {
  if (!_hasScene3d || !_selection || _cameraNodeId.empty())
    return;
  const std::string cameraNodeId = _cameraNodeId;
  const uint32_t viewportWidth = static_cast<uint32_t>(width());
  const uint32_t viewportHeight = static_cast<uint32_t>(height());
  const std::string sceneId = baseSceneId();
  const bool add = (modifiers & PhModCtrl) != 0;
  QPointer<PhScene3dView> view(this);
  QPointer<PhSelectionModel> selection(_selection);
  postSceneTask([view, selection, cameraNodeId, sceneId, rect, viewportWidth,
                 viewportHeight, add](PhScene &scene) {
    if (scene.getSceneType() != PhScene::SceneType::Scene3D)
      return;
    auto *cameraNode = findNode3dById(&scene, cameraNodeId);
    auto *camera =
        cameraNode ? cameraNode->getComponent<PhCameraComponent3d>() : nullptr;
    if (!camera)
      return;
    std::vector<std::string> hitIds;
    for (auto *node : static_cast<PhScene3d &>(scene).pickNodesInRect(
             {static_cast<float>(rect.left()), static_cast<float>(rect.top())},
             {static_cast<float>(rect.right()),
              static_cast<float>(rect.bottom())},
             *camera, viewportWidth, viewportHeight,
             static_cast<uint32_t>(PhNodeFlag::NotSelectable)))
      hitIds.push_back(node->getId());
    if (view && selection)
      QMetaObject::invokeMethod(
          view,
          [view, selection, sceneId, hitIds, add] {
            if (!view || view->baseSceneId() != sceneId || !selection)
              return;
            selection->pick(PhSelectionModel::Kind::Node3d, sceneId, hitIds,
                            add ? PhSelectOp::Add : PhSelectOp::Replace);
          },
          Qt::QueuedConnection);
  });
}

void PhScene3dView::onAfterWheelScroll() {
  // Dolly zoom changed the camera distance; snapshot it.
  captureCameraState();
}

void PhScene3dView::onNavDragBegin() { beginCameraGesture(); }

void PhScene3dView::onNavDrag(NavTool tool, float dx, float dy) {
  auto controller = _cameraComponent;
  if (!controller)
    return;
  postSceneTask([controller, tool, dx, dy](PhScene &) {
    if (tool == Pan)
      controller->panBy(dx, dy);
    else
      controller->zoomBy(dy);
  });
}

void PhScene3dView::onNavDragEnd() {
  // Neither tool turns the view, so the axis gizmo had nothing to follow on
  // the way; the pose only has to be read back once, for the session.
  captureCameraState();
}

void PhScene3dView::doRender() {}

void PhScene3dView::onRuntimeChanged() { updateRuntimeRenderRequest(); }

QSGNode *PhScene3dView::doUpdatePaintNode(QSGNode *oldNode) {
  auto *node = static_cast<PhSceneFrameNode *>(oldNode);
  if (!node) {
    node = new PhSceneFrameNode(this);
    _node = node;
  }
  node->sync(latestRuntimeFrame(), boundingRect(), sharedSurface());
  return node;
}

void PhScene3dView::doInvalidateSceneGraph() { _node = nullptr; }

void PhScene3dView::applyViewportSettings() {
  const auto *settings = PhSettingsServer::section<PhViewportSettings>();
  if (!_cameraComponent || !settings)
    return;
  _cameraComponent->setOrbitSensitivity(settings->orbitSensitivity);
  _cameraComponent->setZoomSensitivity(settings->zoomSensitivity);
  _cameraComponent->setInvertZoom(settings->invertZoom);
}

void PhScene3dView::setShadingMode(int mode) {
  const auto shading = static_cast<PhShadingMode>(mode);
  if (_shadingMode == shading)
    return;
  _shadingMode = shading;
  emit shadingModeChanged();
  updateRuntimeRenderRequest();
}

void PhScene3dView::updateRuntimeRenderRequest() {
  PhSceneRenderRequest request;
  request.enabled = false;
  if (!_hasScene3d) {
    setRuntimeRenderRequest(std::move(request));
    return;
  }
  if (_cameraComponentId.empty()) {
    setRuntimeRenderRequest(std::move(request));
    return;
  }
  const qreal dpr = window() ? window()->effectiveDevicePixelRatio() : 1.0;
  const QSize renderSize = (QSizeF(width(), height()) * dpr).toSize();
  request.width = renderSize.width();
  request.height = renderSize.height();
  request.clearColor = PhColor(0.1f, 0.1f, 0.2f, 1.0f);
  request.cameraId = _cameraComponentId;
  request.selectedObjectIds = _selectedObjectIds;
  request.editorView = true;
  request.shadingMode = _shadingMode;
  request.enabled = request.width > 0 && request.height > 0;
  setRuntimeRenderRequest(std::move(request));
}

static void registerQmlTypes_PhScene3dView() {
  qmlRegisterType<PhScene3dView>("Phantom", 1, 0, "PhScene3dView");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhScene3dView)
