#include "PhScene3dView.hpp"
#include "PhEditorCameraController.hpp"
#include "PhInputTranslator.hpp"
#include <PhCameraComponent3d.hpp>
#include <PhCommandServer.hpp>
#include <PhEngine.hpp>
#include <PhEventServer.hpp>
#include <PhGizmoRenderer.hpp>
#include <PhGraphicsServer.hpp>
#include <PhImage.hpp>
#include <PhNode3d.hpp>
#include <PhScene3d.hpp>
#include <PhScene3dRenderer.hpp>
#include <PhSetPositionCommand.hpp>
#include <PhSetRotationCommand.hpp>
#include <PhSetScaleCommand.hpp>
#include <QCoreApplication>
#include <QMouseEvent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QWheelEvent>
#include <cmath>

static const PhVector3f AXIS_DIRS_WORLD[3] = {
    {1.0f, 0.0f, 0.0f},
    {0.0f, 1.0f, 0.0f},
    {0.0f, 0.0f, 1.0f},
};

class PhScene3dView::PhScene3dViewNode : public QSGTextureProvider,
                                         public QSGSimpleTextureNode {
  Q_OBJECT

public:
  PhScene3dViewNode(QQuickItem *item);
  ~PhScene3dViewNode() override;

  QSGTexture *texture() const override;
  void setScene(PhScene3d *scene);
  void sync();
  void render();

private:
  QQuickItem *_item;
  QQuickWindow *_window;
  qreal _dpr = 1.0;

  PhScene3dRenderer _sceneRenderer;

  QSGTexture *_qsgTexture = nullptr;

  PhScene3d *_scene3d = nullptr;
};

namespace {
bool hasGpuDevice() {
  auto *gs = PhEngine::getInstance().getSubsystem<PhGraphicsServer>();
  return gs && gs->getDevice();
}
} // namespace

PhScene3dView::PhScene3dView(QQuickItem *parent) : QQuickItem(parent) {
  setFlag(QQuickItem::ItemHasContents, true);
  setAcceptedMouseButtons(Qt::AllButtons);
  setAcceptHoverEvents(true);
  _cameraController = new PhEditorCameraController(this);
  connect(this, &QQuickItem::windowChanged, this,
          &PhScene3dView::handleWindowChanged);
}

PhScene3dView::~PhScene3dView() { releaseResources(); }

void PhScene3dView::setScene(PhScene3d *scene) {
  _scene = scene;
  if (_scene) {
    _scene->setGizmoNode(_selectedNode);
    _scene->setEditorOverlaysEnabled(true);
  }
  update();
}

void PhScene3dView::setSelectedNode(PhNode3d *node) {
  _selectedNode = node;
  _gizmoDragAxis = -1;
  if (_scene) {
    _scene->setGizmoNode(node);
  } else {
    qWarning("PhScene3dView::setSelectedNode: no scene set");
  }
  update();
}

int PhScene3dView::gizmoMode() const {
  if (!_scene)
    return 0;
  return static_cast<int>(_scene->getGizmoMode());
}

void PhScene3dView::setGizmoMode(int mode) {
  if (!_scene)
    return;
  auto m = static_cast<GizmoMode>(mode);
  if (_scene->getGizmoMode() == m)
    return;
  _scene->setGizmoMode(m);
  _gizmoDragAxis = -1;
  emit gizmoModeChanged();
  update();
}

void PhScene3dView::setCameraNode(PhNode3d *node) {
  _cameraController->setCameraNode(node);
}

void PhScene3dView::setTargetPosition(const PhVector3f &pos) {
  _cameraController->setTargetPosition(pos);
}

void PhScene3dView::handleWindowChanged(QQuickWindow *window) {
  if (!window) {
    return;
  }

  connect(window, &QQuickWindow::beforeSynchronizing, this,
          &PhScene3dView::handleBeforeSynchronizing, Qt::DirectConnection);
  connect(window, &QQuickWindow::beforeRendering, this,
          &PhScene3dView::handleBeforeRendering, Qt::DirectConnection);
  connect(window, &QQuickWindow::sceneGraphInvalidated, this,
          &PhScene3dView::invalidateSceneGraph, Qt::DirectConnection);
}

void PhScene3dView::handleBeforeSynchronizing() {}

void PhScene3dView::handleBeforeRendering() {
  if (!hasGpuDevice() || !_node) {
    return;
  }

  window()->beginExternalCommands();
  _node->render();
  window()->endExternalCommands();

  update();
  window()->update();
}

QSGNode *PhScene3dView::updatePaintNode(QSGNode *oldNode,
                                        UpdatePaintNodeData *) {
  if (!hasGpuDevice()) {
    return oldNode;
  }

  PhScene3dViewNode *node = static_cast<PhScene3dViewNode *>(oldNode);
  const QSize size = boundingRect().size().toSize();

  if (size.width() <= 0 || size.height() <= 0) {
    delete node;
    _node = nullptr;
    return nullptr;
  }

  if (!node) {
    node = new PhScene3dViewNode(this);
    _node = node;
  }

  if (_scene)
    _scene->flushPendingDeletions();

  node->setScene(_scene);
  node->sync();
  return node;
}

void PhScene3dView::geometryChange(const QRectF &newGeometry,
                                   const QRectF &oldGeometry) {
  QQuickItem::geometryChange(newGeometry, oldGeometry);
  if (newGeometry.size() != oldGeometry.size()) {
    int w = int(newGeometry.width());
    int h = int(newGeometry.height());
    _cameraController->resize(w, h);

    auto *es = PhEngine::getInstance().getSubsystem<PhEventServer>();
    if (es)
      es->pushEvent(_scene,PhViewportResizeEvent{.width = static_cast<uint32_t>(w),
                                         .height = static_cast<uint32_t>(h)});
    update();
  }
}

static PhVector3f worldPosOf(PhNode3d *node) {
  PhMatrix4f m = node->getWorldMatrix();
  return PhVector3f(m(0, 3), m(1, 3), m(2, 3));
}

void PhScene3dView::mousePressEvent(QMouseEvent *e) {
  if (_selectedNode && _scene && e->button() == Qt::LeftButton) {
    auto [rayOrigin, rayDir] = computeRay(e->position());
    PhVector3f gizmoPos = worldPosOf(_selectedNode);
    PhVector3f camPos = rayOrigin;
    auto *gr = _scene->getGizmoRenderer();
    int axis = gr->hitTest(rayOrigin, rayDir, gizmoPos, camPos);
    if (axis >= 0) {
      _gizmoDragAxis = axis;
      _gizmoDragWorldStart = gizmoPos;

      GizmoMode mode = _scene->getGizmoMode();
      if (mode == GizmoMode::Translate) {
        _gizmoDragNodeStart = _selectedNode->transform().position();
        _gizmoDragParamStart = gr->axisParam(rayOrigin, rayDir, gizmoPos, axis);
      } else if (mode == GizmoMode::Rotate) {
        _gizmoDragRotStart = _selectedNode->transform().rotation();
        float a = gr->angleParam(rayOrigin, rayDir, gizmoPos, axis);
        _gizmoDragAngleLast = a;
        _gizmoDragAngleAccum = 0.0f;
      } else { // Scale
        _gizmoDragScaleStart = _selectedNode->transform().scale();
        _gizmoDragNodeStart = _selectedNode->transform().position();
        _gizmoDragParamStart = gr->axisParam(rayOrigin, rayDir, gizmoPos, axis);
        _gizmoDragWorldScale = (camPos - gizmoPos).norm() * 0.10f;
        if (_gizmoDragWorldScale < 1e-4f)
          _gizmoDragWorldScale = 1e-4f;
      }

      grabMouse();
      setKeepMouseGrab(true);
      e->accept();
      update();
      return;
    }
  }

  // Gizmo did not consume — forward to engine event system
  auto *es = PhEngine::getInstance().getSubsystem<PhEventServer>();
  if (es)
    es->pushEvent(_scene,PhInputTranslator::toPhMouseButtonEvent(
        e, PhMouseButtonEvent::Action::Press));

  if (_cameraController->isDragging()) {
    grabMouse();
    setKeepMouseGrab(true);
    e->accept();
    update();
  }
}

void PhScene3dView::mouseMoveEvent(QMouseEvent *e) {
  if (_gizmoDragAxis >= 0 && _selectedNode && _scene) {
    auto [rayOrigin, rayDir] = computeRay(e->position());
    auto *gr = _scene->getGizmoRenderer();
    GizmoMode mode = _scene->getGizmoMode();

    if (mode == GizmoMode::Translate) {
      float t = gr->axisParam(rayOrigin, rayDir, _gizmoDragWorldStart, _gizmoDragAxis);
      PhVector3f delta = AXIS_DIRS_WORLD[_gizmoDragAxis] * (t - _gizmoDragParamStart);
      _selectedNode->transform().setPosition(_gizmoDragNodeStart + delta);

    } else if (mode == GizmoMode::Rotate) {
      float angleNow = gr->angleParam(rayOrigin, rayDir, _gizmoDragWorldStart, _gizmoDragAxis);
      float delta = angleNow - _gizmoDragAngleLast;
      if (delta >  static_cast<float>(M_PI)) delta -= 2.0f * static_cast<float>(M_PI);
      if (delta < -static_cast<float>(M_PI)) delta += 2.0f * static_cast<float>(M_PI);
      _gizmoDragAngleLast = angleNow;
      _gizmoDragAngleAccum += delta;

      PhQuaternionf axisRot(AXIS_DIRS_WORLD[_gizmoDragAxis], _gizmoDragAngleAccum);
      _selectedNode->transform().setRotation((axisRot * _gizmoDragRotStart).normalized());

    } else { // Scale
      float t = gr->axisParam(rayOrigin, rayDir, _gizmoDragWorldStart, _gizmoDragAxis);
      float scaleDelta = (t - _gizmoDragParamStart) / _gizmoDragWorldScale;
      PhVector3f newScale = _gizmoDragScaleStart;
      float *sc = &newScale.x();
      const float *sc0 = &_gizmoDragScaleStart.x();
      sc[_gizmoDragAxis] = std::max(0.001f, sc0[_gizmoDragAxis] + scaleDelta);
      _selectedNode->transform().setScale(newScale);
    }

    e->accept();
    update();
    return;
  }

  auto *es = PhEngine::getInstance().getSubsystem<PhEventServer>();
  if (es) {
    es->pushEvent(_scene,PhMouseMoveEvent{
        .x = static_cast<float>(e->position().x()),
        .y = static_cast<float>(e->position().y()),
        .dx = 0.0f,
        .dy = 0.0f,
    });
  }

  if (_cameraController->isDragging()) {
    e->accept();
    update();
  }
}

void PhScene3dView::mouseReleaseEvent(QMouseEvent *e) {
  if (_gizmoDragAxis >= 0 && _selectedNode && _scene) {
    auto &engine = PhEngine::getInstance();
    auto *cs = engine.getSubsystem<PhCommandServer>();
    GizmoMode mode = _scene->getGizmoMode();

    if (mode == GizmoMode::Translate) {
      PhVector3f finalPos = _selectedNode->transform().position();
      _selectedNode->transform().setPosition(_gizmoDragNodeStart);
      if (cs)
        cs->execute(std::make_unique<PhSetPositionCommand>(_selectedNode, finalPos));

    } else if (mode == GizmoMode::Rotate) {
      PhQuaternionf finalRot = _selectedNode->transform().rotation();
      _selectedNode->transform().setRotation(_gizmoDragRotStart);
      if (cs)
        cs->execute(std::make_unique<PhSetRotationCommand>(_selectedNode, finalRot));

    } else { // Scale
      PhVector3f finalScale = _selectedNode->transform().scale();
      _selectedNode->transform().setScale(_gizmoDragScaleStart);
      if (cs)
        cs->execute(std::make_unique<PhSetScaleCommand>(_selectedNode, finalScale));
    }

    _gizmoDragAxis = -1;
    setKeepMouseGrab(false);
    ungrabMouse();
    e->accept();
    update();
    return;
  }

  auto *es = PhEngine::getInstance().getSubsystem<PhEventServer>();
  if (es)
    es->pushEvent(_scene,PhInputTranslator::toPhMouseButtonEvent(
        e, PhMouseButtonEvent::Action::Release));

  if (!_cameraController->isDragging()) {
    setKeepMouseGrab(false);
    ungrabMouse();
  }
  if (e->isAccepted())
    update();
}

void PhScene3dView::hoverEnterEvent(QHoverEvent *) {
  _cameraController->setEnabled(true);
}

void PhScene3dView::hoverLeaveEvent(QHoverEvent *) {
  _cameraController->setEnabled(false);
}

void PhScene3dView::hoverMoveEvent(QHoverEvent *e) {
  if (!_selectedNode || !_scene || _gizmoDragAxis >= 0)
    return;

  auto [rayOrigin, rayDir] = computeRay(e->position());
  PhVector3f gizmoPos = worldPosOf(_selectedNode);
  int axis = _scene->getGizmoRenderer()->hitTest(rayOrigin, rayDir, gizmoPos, rayOrigin);
  _scene->setGizmoHighlightAxis(axis);
  update();
}

void PhScene3dView::wheelEvent(QWheelEvent *e) {
  auto *es = PhEngine::getInstance().getSubsystem<PhEventServer>();
  if (es) {
    es->pushEvent(_scene,PhInputTranslator::toPhMouseScrollEvent(e));
    e->accept();
  }
  if (e->isAccepted())
    update();
}

void PhScene3dView::invalidateSceneGraph() {
  _node = nullptr;
}

void PhScene3dView::releaseResources() {
  _node = nullptr;
}

std::pair<PhVector3f, PhVector3f>
PhScene3dView::computeRay(const QPointF &screenPos) const {
  if (!_scene || !_scene->getActiveCamera())
    return {{}, {}};

  float ndcX = static_cast<float>(2.0 * screenPos.x() / width()) - 1.0f;
  float ndcY = 1.0f - static_cast<float>(2.0 * screenPos.y() / height());

  PhMatrix4f invVP = _scene->getActiveCamera()->getViewProjectionMatrix().inverse();

  auto unproject = [&](float z) -> PhVector3f {
    auto h = invVP * PhVector4f(ndcX, ndcY, z, 1.0f);
    float w = h(3);
    return PhVector3f(h(0) / w, h(1) / w, h(2) / w);
  };

  PhVector3f near = unproject(0.0f);
  PhVector3f far = unproject(1.0f);
  return {near, (far - near).normalized()};
}

PhScene3dView::PhScene3dViewNode::PhScene3dViewNode(QQuickItem *item)
    : _item(item) {
  _window = item->window();
}

PhScene3dView::PhScene3dViewNode::~PhScene3dViewNode() {
  if (_qsgTexture) {
    delete _qsgTexture;
    _qsgTexture = nullptr;
  }
}

QSGTexture *PhScene3dView::PhScene3dViewNode::texture() const {
  return QSGSimpleTextureNode::texture();
}

void PhScene3dView::PhScene3dViewNode::setScene(PhScene3d *scene) {
  _scene3d = scene;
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
  if (!_sceneRenderer.isReady() || !_scene3d) {
    return;
  }

  if (_sceneRenderer.render(*_scene3d)) {
    const PhImage *img = _sceneRenderer.image();
    if (img) {
      QImage qimg(img->data(), img->width(), img->height(), img->width() * 4,
                  QImage::Format_RGBA8888);
      if (_qsgTexture) {
        delete _qsgTexture;
      }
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
