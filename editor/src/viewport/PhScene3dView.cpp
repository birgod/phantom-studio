#include "PhScene3dView.hpp"
#include "PhViewportSettings.hpp"
#include <PhCameraComponent3d.hpp>
#include <PhEngine.hpp>
#include <PhImage.hpp>
#include <PhNode3d.hpp>
#include <PhScene3d.hpp>
#include <PhSettingsServer.hpp>
#include <QColor>
#include <QCoreApplication>
#include <QImage>
#include <QMouseEvent>
#include <QPointer>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QtQuick/private/qsgplaintexture_p.h>
#include <vector>

namespace {
PhNode3d *findNode3dById(PhScene *scene, const std::string &id) {
  if (!scene || scene->getSceneType() != PhScene::SceneType::Scene3D ||
      id.empty())
    return nullptr;
  return dynamic_cast<PhNode3d *>(scene->findObjectById(id));
}
} // namespace

class PhScene3dView::PhScene3dViewNode : public QSGTextureProvider,
                                         public QSGSimpleTextureNode {
  Q_OBJECT

public:
  PhScene3dViewNode(QQuickItem *item);
  ~PhScene3dViewNode() override;

  QSGTexture *texture() const override;
  void sync();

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
  const std::string objectId =
      (selection.kind == PhSelectionModel::Kind::Node3d &&
       selection.isForSceneId(baseSceneId()))
          ? selection.objectId
          : std::string{};
  setSelectedNodeId(objectId);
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

void PhScene3dView::beginNavOrbit() {
  auto controller = _cameraComponent;
  if (!controller)
    return;
  postSceneTask([controller](PhScene &) { controller->beginOrbit(); });
}

void PhScene3dView::navOrbit(qreal dxPixels, qreal dyPixels) {
  auto controller = _cameraComponent;
  if (!controller)
    return;
  // Match the viewport orbit's sign convention (it negates the raw delta) so
  // dragging the gizmo turns the view the same way as dragging in the scene.
  const float dx = -static_cast<float>(dxPixels);
  const float dy = -static_cast<float>(dyPixels);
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
  // modifier is held (Shift pans, Alt is reserved); a plain left-drag orbits.
  _pressForSelect = !consumed &&
                    event.button == PhMouseButtonEvent::Button::Left &&
                    !(event.modifiers & (PhModShift | PhModAlt));
  if (_pressForSelect)
    _pressPos = QPointF(event.x, event.y);

  // Only a middle-button press starts a camera orbit/pan; track it so the nav
  // gizmo orientation can be refreshed as the view moves.
  _cameraDragging =
      !consumed && event.button == PhMouseButtonEvent::Button::Middle;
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
  if (qAbs(d.x()) + qAbs(d.y()) > 4.0)
    return;

  if (_cameraNodeId.empty())
    return;
  const std::string cameraNodeId = _cameraNodeId;
  const uint32_t viewportWidth = static_cast<uint32_t>(width());
  const uint32_t viewportHeight = static_cast<uint32_t>(height());
  const std::string sceneId = baseSceneId();
  QPointer<PhScene3dView> view(this);
  QPointer<PhSelectionModel> selection(_selection);
  postSceneTask([view, selection, cameraNodeId, sceneId, x = event.x,
                 y = event.y, viewportWidth, viewportHeight](PhScene &scene) {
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
    const std::string hitId = hit ? hit->getId() : std::string{};
    if (view && selection)
      QMetaObject::invokeMethod(
          view,
          [view, selection, sceneId, hitId] {
            if (!view || view->baseSceneId() != sceneId || !selection)
              return;
            if (!selection->selectObjectId(PhSelectionModel::Kind::Node3d,
                                           hitId, sceneId))
              selection->selectSceneId(sceneId);
          },
          Qt::QueuedConnection);
  });
}

void PhScene3dView::onAfterWheelScroll() {
  // Dolly zoom changed the camera distance; snapshot it.
  captureCameraState();
}

void PhScene3dView::doRender() {}

void PhScene3dView::onRuntimeChanged() { updateRuntimeRenderRequest(); }

QSGNode *PhScene3dView::doUpdatePaintNode(QSGNode *oldNode) {
  PhScene3dViewNode *node = static_cast<PhScene3dViewNode *>(oldNode);
  if (!node) {
    node = new PhScene3dViewNode(this);
    _node = node;
  }
  node->sync();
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
  if (!_selectedObjectId.empty())
    request.selectedObjectIds.push_back(_selectedObjectId);
  request.editorView = true;
  request.shadingMode = _shadingMode;
  request.enabled = request.width > 0 && request.height > 0;
  setRuntimeRenderRequest(std::move(request));
}

// ---------------------------------------------------------------------------
// PhScene3dViewNode
// ---------------------------------------------------------------------------
PhScene3dView::PhScene3dViewNode::PhScene3dViewNode(QQuickItem *item)
    : _item(item) {
  _window = item->window();
}

PhScene3dView::PhScene3dViewNode::~PhScene3dViewNode() { delete _plainTexture; }

QSGTexture *PhScene3dView::PhScene3dViewNode::texture() const {
  return QSGSimpleTextureNode::texture();
}

void PhScene3dView::PhScene3dViewNode::sync() {
  auto *view = static_cast<PhScene3dView *>(_item);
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
      setTextureCoordinatesTransform(QSGSimpleTextureNode::NoTransform);
      setFiltering(QSGTexture::Linear);
    }
    // Re-upload into the existing GPU texture (recreated only if the size
    // changes), instead of allocating a fresh texture every frame.
    _plainTexture->setHasAlphaChannel(false);
    _plainTexture->setImage(qimg);
    markDirty(QSGNode::DirtyMaterial);
    _frameIndex = frame->frameIndex;
  } else if (!_plainTexture) {
    // No engine frame has arrived yet. A QSGSimpleTextureNode with a null
    // texture makes the renderer call updateSampledImage() with no image, which
    // on the D3D12 RHI backend fails to build a pipeline and wedges the scene
    // graph until the next resize. Present a 1x1 transparent placeholder so the
    // node is always renderable; it is replaced the moment a real frame lands.
    QImage placeholder(1, 1, QImage::Format_RGBA8888);
    placeholder.fill(Qt::transparent);
    _plainTexture = new QSGPlainTexture();
    _plainTexture->setImage(placeholder);
    setTexture(_plainTexture);
    setFiltering(QSGTexture::Linear);
  }
  setRect(_item->boundingRect());
}

static void registerQmlTypes_PhScene3dView() {
  qmlRegisterType<PhScene3dView>("Phantom", 1, 0, "PhScene3dView");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhScene3dView)

#include "PhScene3dView.moc"
