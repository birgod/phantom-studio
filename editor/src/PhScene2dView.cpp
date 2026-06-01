#include "PhScene2dView.hpp"
#include "PhInputTranslator.hpp"
#include <PhAssetServer.hpp>
#include <PhCommandServer.hpp>
#include <PhEngine.hpp>
#include <PhEventServer.hpp>
#include <PhGraphicsServer.hpp>
#include <PhImage.hpp>
#include <PhImageTexture.hpp>
#include <PhNode2d.hpp>
#include <PhResizeNode2dCommand.hpp>
#include <PhResourceServer.hpp>
#include <PhScene2d.hpp>
#include <PhScene2dRenderer.hpp>
#include <PhSetPosition2dCommand.hpp>
#include <PhSetRotation2dCommand.hpp>
#include <PhSpriteRendererComponent2d.hpp>
#include <PhTexture.hpp>
#include <QCoreApplication>
#include <QFileInfo>
#include <QMouseEvent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QSGFlatColorMaterial>
#include <QSGGeometry>
#include <QSGGeometryNode>
#include <QWheelEvent>
#include <cmath>

static constexpr float kHandleSize =
    5.0f; // half-size of square handle in viewport px
static constexpr float kRotHandleRadius =
    6.0f; // rotation circle radius in viewport px
static constexpr float kRotHandleOffset = 30.0f; // canvas px above top edge
static constexpr float kHitRadius =
    8.0f; // hit test radius for handles in viewport px

// ---- PhScene2dViewNode ----

class PhScene2dView::PhScene2dViewNode : public QSGTextureProvider,
                                         public QSGSimpleTextureNode {
  Q_OBJECT

public:
  explicit PhScene2dViewNode(QQuickItem *item);
  ~PhScene2dViewNode() override;

  QSGTexture *texture() const override;
  void setScene(PhScene2d *scene);
  void sync(const QRectF &itemRect, float zoom, const QPointF &offset);
  void updateTextures();
  void render();

private:
  QQuickItem *_item;
  QQuickWindow *_window;

  PhScene2dRenderer _sceneRenderer;
  QSGTexture *_qsgTexture = nullptr;
  PhScene2d *_scene2d = nullptr;

  QRectF _canvasRect;
};

// ---- PhGizmoSGNode ----

class PhScene2dView::PhGizmoSGNode : public QSGNode {
public:
  PhGizmoSGNode();

  void sync(const GizmoHandlePositions &handles);

private:
  QSGGeometryNode *_lineNode = nullptr;
  QSGGeometryNode *_fillNode = nullptr;

  void updateLines(const GizmoHandlePositions &h);
  void updateFills(const GizmoHandlePositions &h);
};

// ---- Helpers ----

namespace {

bool hasGpuDevice() {
  auto *gs = PhEngine::getInstance().getSubsystem<PhGraphicsServer>();
  return gs && gs->getDevice();
}

QPointF rotatePoint(const QPointF &p, float deg) {
  float rad = deg * static_cast<float>(M_PI) / 180.0f;
  float c = std::cos(rad);
  float s = std::sin(rad);
  return {p.x() * c - p.y() * s, p.x() * s + p.y() * c};
}

bool hitHandle(const QPointF &vp, const QPointF &handleVP) {
  QPointF d = vp - handleVP;
  return d.x() * d.x() + d.y() * d.y() <= kHitRadius * kHitRadius;
}

} // namespace

// ---- PhScene2dView ----

PhScene2dView::PhScene2dView(QQuickItem *parent) : QQuickItem(parent) {
  setFlag(QQuickItem::ItemHasContents, true);
  setAcceptedMouseButtons(Qt::AllButtons);
  setAcceptHoverEvents(true);
  connect(this, &QQuickItem::windowChanged, this,
          &PhScene2dView::handleWindowChanged);
}

PhScene2dView::~PhScene2dView() { releaseResources(); }

void PhScene2dView::setScene(PhScene2d *scene) {
  _scene = scene;
  update();
}

void PhScene2dView::setSelectedNode(PhNode2d *node) {
  _selectedNode = node;
  update();
}

PhNode2d *PhScene2dView::selectedNode() const { return _selectedNode; }

float PhScene2dView::viewZoom() const { return _viewZoom; }

QPointF PhScene2dView::viewOffset() const { return _viewOffset; }

void PhScene2dView::resetView() {
  _viewZoom = 1.0f;
  _viewOffset = {0.0f, 0.0f};
  emit viewChanged();
  update();
}

void PhScene2dView::handleWindowChanged(QQuickWindow *window) {
  if (!window)
    return;
  connect(window, &QQuickWindow::beforeSynchronizing, this,
          &PhScene2dView::handleBeforeSynchronizing, Qt::DirectConnection);
  connect(window, &QQuickWindow::beforeRendering, this,
          &PhScene2dView::handleBeforeRendering, Qt::DirectConnection);
  connect(window, &QQuickWindow::sceneGraphInvalidated, this,
          &PhScene2dView::invalidateSceneGraph, Qt::DirectConnection);
}

void PhScene2dView::handleBeforeSynchronizing() {}

void PhScene2dView::handleBeforeRendering() {
  if (!hasGpuDevice() || !_sceneNode)
    return;

  // Update streaming textures BEFORE beginExternalCommands.
  // SDL_WaitForGPUIdle (called inside texture upload submit) must not run
  // while Qt's Vulkan resources are in external-command mode.
  _sceneNode->updateTextures();
  window()->beginExternalCommands();
  _sceneNode->render();
  window()->endExternalCommands();
  update();
  window()->update();
}

QSGNode *PhScene2dView::updatePaintNode(QSGNode *oldNode,
                                        UpdatePaintNodeData *) {
  if (!hasGpuDevice())
    return oldNode;

  const QSize size = boundingRect().size().toSize();
  if (size.width() <= 0 || size.height() <= 0) {
    delete oldNode;
    _sceneNode = nullptr;
    _gizmoSGNode = nullptr;
    return nullptr;
  }

  QSGNode *root = oldNode;
  if (!root) {
    root = new QSGNode();
    auto *sceneNode = new PhScene2dViewNode(this);
    auto *gizmoNode = new PhGizmoSGNode();
    root->appendChildNode(sceneNode);
    root->appendChildNode(gizmoNode);
    _sceneNode = sceneNode;
    _gizmoSGNode = gizmoNode;
  }

  if (_scene)
    _scene->flushPendingDeletions();

  float cw = _scene ? static_cast<float>(_scene->getCanvasWidth()) : 1920.0f;
  float ch = _scene ? static_cast<float>(_scene->getCanvasHeight()) : 1080.0f;
  float vpCx = static_cast<float>(width()) * 0.5f;
  float vpCy = static_cast<float>(height()) * 0.5f;
  float scaledW = cw * _viewZoom;
  float scaledH = ch * _viewZoom;
  QRectF canvasRect(vpCx - scaledW * 0.5f + _viewOffset.x(),
                    vpCy - scaledH * 0.5f + _viewOffset.y(), scaledW, scaledH);

  _sceneNode->setScene(_scene);
  _sceneNode->sync(canvasRect, _viewZoom, _viewOffset);

  _gizmoSGNode->sync(computeGizmoHandles());

  return root;
}

void PhScene2dView::geometryChange(const QRectF &newGeometry,
                                   const QRectF &oldGeometry) {
  QQuickItem::geometryChange(newGeometry, oldGeometry);
  if (newGeometry.size() != oldGeometry.size())
    update();
}

QPointF PhScene2dView::viewportToCanvas(const QPointF &vp) const {
  float vpCx = static_cast<float>(width()) * 0.5f;
  float vpCy = static_cast<float>(height()) * 0.5f;
  float cx = (static_cast<float>(vp.x()) - vpCx -
              static_cast<float>(_viewOffset.x())) /
                 _viewZoom +
             (_scene ? _scene->getCanvasWidth() * 0.5f : 0.0f);
  // Canvas Y is Y-up (origin at bottom-left); viewport Y grows downward, so
  // invert.
  float cy = -((static_cast<float>(vp.y()) - vpCy -
                static_cast<float>(_viewOffset.y())) /
               _viewZoom) +
             (_scene ? _scene->getCanvasHeight() * 0.5f : 0.0f);
  return {static_cast<qreal>(cx), static_cast<qreal>(cy)};
}

QPointF PhScene2dView::canvasToViewport(const QPointF &cp) const {
  float vpCx = static_cast<float>(width()) * 0.5f;
  float vpCy = static_cast<float>(height()) * 0.5f;
  float cw2 = _scene ? _scene->getCanvasWidth() * 0.5f : 0.0f;
  float ch2 = _scene ? _scene->getCanvasHeight() * 0.5f : 0.0f;
  float vx = (static_cast<float>(cp.x()) - cw2) * _viewZoom + vpCx +
             static_cast<float>(_viewOffset.x());
  // Canvas Y is Y-up; invert when converting to viewport Y-down.
  float vy = -(static_cast<float>(cp.y()) - ch2) * _viewZoom + vpCy +
             static_cast<float>(_viewOffset.y());
  return {static_cast<qreal>(vx), static_cast<qreal>(vy)};
}

PhNode2d *PhScene2dView::hitTest(const QPointF &canvasPos) const {
  if (!_scene)
    return nullptr;

  float cx = static_cast<float>(canvasPos.x());
  float cy = static_cast<float>(canvasPos.y());

  PhNode2d *result = nullptr;
  int topZ = std::numeric_limits<int>::min();

  std::function<void(PhNode2d *)> test = [&](PhNode2d *node) {
    if (!node || !node->isActiveInHierarchy())
      return;
    if (node->hasFlag(PhNode2dFlag::NotSelectable) ||
        node->hasFlag(PhNode2dFlag::HiddenInHierarchy))
      return;

    const auto &pos = node->position();
    const auto &sz = node->size();
    const auto &sc = node->scale();
    const auto &piv = node->pivot();
    float rot = node->rotation();

    float ex = sz.x() * sc.x();
    float ey = sz.y() * sc.y();

    // Transform to local space (account for rotation)
    float dx = cx - pos.x();
    float dy = cy - pos.y();
    float rad = -rot * static_cast<float>(M_PI) / 180.0f;
    float cosR = std::cos(rad);
    float sinR = std::sin(rad);
    float lx = dx * cosR - dy * sinR;
    float ly = dx * sinR + dy * cosR;

    if (lx >= -piv.x() * ex && lx <= (1.0f - piv.x()) * ex &&
        ly >= -piv.y() * ey && ly <= (1.0f - piv.y()) * ey) {
      if (node->zOrder() > topZ || result == nullptr) {
        topZ = node->zOrder();
        result = node;
      }
    }

    for (size_t i = 0; i < node->getChildCount(); ++i)
      test(node->getChild(i));
  };

  test(_scene->getRootNode());
  return result;
}

PhScene2dView::GizmoHandlePositions PhScene2dView::computeGizmoHandles() const {
  GizmoHandlePositions h;
  if (!_selectedNode || !_scene)
    return h;

  const auto &pos = _selectedNode->position();
  const auto &sz = _selectedNode->size();
  const auto &sc = _selectedNode->scale();
  const auto &piv = _selectedNode->pivot();
  float rot = _selectedNode->rotation();

  float ex = sz.x() * sc.x();
  float ey = sz.y() * sc.y();

  float left = -piv.x() * ex;
  float right = (1.0f - piv.x()) * ex;
  float top = -piv.y() * ey;
  float bottom = (1.0f - piv.y()) * ey;
  float midX = (left + right) * 0.5f;
  float midY = (top + bottom) * 0.5f;

  QPointF origin(pos.x(), pos.y());

  auto toVP = [&](float lx, float ly) -> QPointF {
    QPointF canvas = origin + rotatePoint({lx, ly}, rot);
    return canvasToViewport(canvas);
  };

  h.tl = toVP(left, top);
  h.tc = toVP(midX, top);
  h.tr = toVP(right, top);
  h.ml = toVP(left, midY);
  h.mr = toVP(right, midY);
  h.bl = toVP(left, bottom);
  h.bc = toVP(midX, bottom);
  h.br = toVP(right, bottom);

  // Rotation handle: above top-center in Y-up canvas space (larger Y = visually
  // up).
  h.rotHandle = toVP(midX, bottom + kRotHandleOffset);
  h.valid = true;
  return h;
}

GizmoHandle2d PhScene2dView::hitTestGizmo(const QPointF &vp) const {
  if (!_selectedNode || !_scene)
    return GizmoHandle2d::None;

  auto h = computeGizmoHandles();
  if (!h.valid)
    return GizmoHandle2d::None;

  // Test handles in order of priority: rotation, corners, edges, body
  if (hitHandle(vp, h.rotHandle))
    return GizmoHandle2d::RotateHandle;
  if (hitHandle(vp, h.tl))
    return GizmoHandle2d::TL;
  if (hitHandle(vp, h.tr))
    return GizmoHandle2d::TR;
  if (hitHandle(vp, h.bl))
    return GizmoHandle2d::BL;
  if (hitHandle(vp, h.br))
    return GizmoHandle2d::BR;
  if (hitHandle(vp, h.tc))
    return GizmoHandle2d::TC;
  if (hitHandle(vp, h.bc))
    return GizmoHandle2d::BC;
  if (hitHandle(vp, h.ml))
    return GizmoHandle2d::ML;
  if (hitHandle(vp, h.mr))
    return GizmoHandle2d::MR;

  // Test body (rotated rect)
  QPointF canvasPos = viewportToCanvas(vp);
  const auto &pos = _selectedNode->position();
  const auto &sz = _selectedNode->size();
  const auto &sc = _selectedNode->scale();
  const auto &piv = _selectedNode->pivot();
  float rot = _selectedNode->rotation();
  float ex = sz.x() * sc.x();
  float ey = sz.y() * sc.y();
  float dx = static_cast<float>(canvasPos.x()) - pos.x();
  float dy = static_cast<float>(canvasPos.y()) - pos.y();
  float rad = -rot * static_cast<float>(M_PI) / 180.0f;
  float lx = dx * std::cos(rad) - dy * std::sin(rad);
  float ly = dx * std::sin(rad) + dy * std::cos(rad);
  if (lx >= -piv.x() * ex && lx <= (1.0f - piv.x()) * ex &&
      ly >= -piv.y() * ey && ly <= (1.0f - piv.y()) * ey)
    return GizmoHandle2d::Body;

  return GizmoHandle2d::None;
}

Qt::CursorShape PhScene2dView::cursorForHandle(GizmoHandle2d handle) const {
  switch (handle) {
  case GizmoHandle2d::RotateHandle:
    return Qt::CrossCursor;
  case GizmoHandle2d::TL:
  case GizmoHandle2d::BR:
    return Qt::SizeFDiagCursor;
  case GizmoHandle2d::TR:
  case GizmoHandle2d::BL:
    return Qt::SizeBDiagCursor;
  case GizmoHandle2d::TC:
  case GizmoHandle2d::BC:
    return Qt::SizeVerCursor;
  case GizmoHandle2d::ML:
  case GizmoHandle2d::MR:
    return Qt::SizeHorCursor;
  case GizmoHandle2d::Body:
    return Qt::SizeAllCursor;
  default:
    return Qt::ArrowCursor;
  }
}

void PhScene2dView::applyResize(const QPointF &canvasMouse) {
  if (!_selectedNode)
    return;

  float rot = _resizeDragStartRot;
  float rad = -rot * static_cast<float>(M_PI) / 180.0f;
  float cosR = std::cos(rad);
  float sinR = std::sin(rad);

  // Fixed canvas point stays the same; mouse is the opposite handle
  float mx = static_cast<float>(canvasMouse.x());
  float my = static_cast<float>(canvasMouse.y());
  float fx = static_cast<float>(_resizeFixedCanvas.x());
  float fy = static_cast<float>(_resizeFixedCanvas.y());

  // Vector from fixed to mouse in canvas space
  float dcx = mx - fx;
  float dcy = my - fy;

  // Rotate into node local space
  float localW = dcx * cosR - dcy * sinR;
  float localH = dcx * sinR + dcy * cosR;

  const auto &sc = _selectedNode->scale();
  const auto &piv = _selectedNode->pivot();

  float newEx = 0.0f, newEy = 0.0f;

  switch (_resizeHandle) {
  // Corner handles: both dimensions change
  case GizmoHandle2d::BR:
    newEx = localW;
    newEy = localH;
    break;
  case GizmoHandle2d::TL:
    newEx = -localW;
    newEy = -localH;
    break;
  case GizmoHandle2d::TR:
    newEx = localW;
    newEy = -localH;
    break;
  case GizmoHandle2d::BL:
    newEx = -localW;
    newEy = localH;
    break;
  // Edge handles: one dimension changes
  case GizmoHandle2d::TC:
    newEx = _resizeDragStartSize.x() * sc.x();
    newEy = -localH;
    break;
  case GizmoHandle2d::BC:
    newEx = _resizeDragStartSize.x() * sc.x();
    newEy = localH;
    break;
  case GizmoHandle2d::ML:
    newEx = -localW;
    newEy = _resizeDragStartSize.y() * sc.y();
    break;
  case GizmoHandle2d::MR:
    newEx = localW;
    newEy = _resizeDragStartSize.y() * sc.y();
    break;
  default:
    return;
  }

  const float kMinSize = 4.0f;
  newEx = std::max(newEx, kMinSize);
  newEy = std::max(newEy, kMinSize);

  float newSzX = newEx / sc.x();
  float newSzY = newEy / sc.y();

  // Compute new pivot canvas position such that fixed point stays fixed
  float cosRev = std::cos(rot * static_cast<float>(M_PI) / 180.0f);
  float sinRev = std::sin(rot * static_cast<float>(M_PI) / 180.0f);
  float pivLocalX = 0.0f, pivLocalY = 0.0f;

  switch (_resizeHandle) {
  case GizmoHandle2d::BR:
    pivLocalX = piv.x() * newEx;
    pivLocalY = piv.y() * newEy;
    break;
  case GizmoHandle2d::TL:
    pivLocalX = -(1.0f - piv.x()) * newEx;
    pivLocalY = -(1.0f - piv.y()) * newEy;
    break;
  case GizmoHandle2d::TR:
    pivLocalX = piv.x() * newEx; // wait wrong, BR means fixed=TL
    pivLocalY = -(1.0f - piv.y()) * newEy;
    break;
  case GizmoHandle2d::BL:
    pivLocalX = -(1.0f - piv.x()) * newEx;
    pivLocalY = piv.y() * newEy;
    break;
  case GizmoHandle2d::TC:
    pivLocalX = 0.0f; // fixed center stays at same X relative to pivot
    pivLocalY = -(1.0f - piv.y()) * newEy;
    break;
  case GizmoHandle2d::BC:
    pivLocalX = 0.0f;
    pivLocalY = piv.y() * newEy;
    break;
  case GizmoHandle2d::ML:
    pivLocalX = -(1.0f - piv.x()) * newEx;
    pivLocalY = 0.0f;
    break;
  case GizmoHandle2d::MR:
    pivLocalX = piv.x() * newEx;
    pivLocalY = 0.0f;
    break;
  default:
    break;
  }

  float newPosX = fx + pivLocalX * cosRev - pivLocalY * sinRev;
  float newPosY = fy + pivLocalX * sinRev + pivLocalY * cosRev;

  _selectedNode->setSize(PhVector2f(newSzX, newSzY));
  _selectedNode->setPosition(PhVector2f(newPosX, newPosY));
}

void PhScene2dView::mousePressEvent(QMouseEvent *e) {
  auto *es = PhEngine::getInstance().getSubsystem<PhEventServer>();
  if (es)
    es->pushEvent(_scene, PhInputTranslator::toPhMouseButtonEvent(
                              e, PhMouseButtonEvent::Action::Press));

  if (e->button() == Qt::MiddleButton ||
      (e->button() == Qt::LeftButton && e->modifiers() & Qt::AltModifier)) {
    _panning = true;
    _panStartMouse = e->position();
    _panStartOffset = _viewOffset;
    grabMouse();
    setKeepMouseGrab(true);
    e->accept();
    return;
  }

  if (e->button() == Qt::LeftButton) {
    QPointF vp = e->position();

    // Check gizmo handles first (if a node is selected)
    GizmoHandle2d gizmoHit = hitTestGizmo(vp);

    if (gizmoHit == GizmoHandle2d::RotateHandle && _selectedNode) {
      _rotatingNode = true;
      QPointF canvasPos = viewportToCanvas(vp);
      _rotatePivotCanvas =
          QPointF(_selectedNode->position().x(), _selectedNode->position().y());
      QPointF delta = canvasPos - _rotatePivotCanvas;
      _rotateDragStartAngle = std::atan2(static_cast<float>(delta.y()),
                                         static_cast<float>(delta.x())) *
                              180.0f / static_cast<float>(M_PI);
      _rotateDragStartNodeRot = _selectedNode->rotation();
      grabMouse();
      setKeepMouseGrab(true);
      e->accept();
      return;
    }

    if (gizmoHit != GizmoHandle2d::None && gizmoHit != GizmoHandle2d::Body &&
        _selectedNode) {
      // Start resize
      _resizeHandle = gizmoHit;
      _resizeDragStartSize = _selectedNode->size();
      _resizeDragStartPos = _selectedNode->position();
      _resizeDragStartRot = _selectedNode->rotation();

      const auto &pos = _selectedNode->position();
      const auto &sz = _selectedNode->size();
      const auto &sc = _selectedNode->scale();
      const auto &piv = _selectedNode->pivot();
      float rot = _resizeDragStartRot;

      float ex = sz.x() * sc.x();
      float ey = sz.y() * sc.y();

      // Fixed point = opposite corner/edge in canvas space
      float fixedLocalX = 0.0f, fixedLocalY = 0.0f;
      switch (gizmoHit) {
      case GizmoHandle2d::TL:
        fixedLocalX = (1.0f - piv.x()) * ex;
        fixedLocalY = (1.0f - piv.y()) * ey;
        break;
      case GizmoHandle2d::TR:
        fixedLocalX = -piv.x() * ex;
        fixedLocalY = (1.0f - piv.y()) * ey;
        break;
      case GizmoHandle2d::BL:
        fixedLocalX = (1.0f - piv.x()) * ex;
        fixedLocalY = -piv.y() * ey;
        break;
      case GizmoHandle2d::BR:
        fixedLocalX = -piv.x() * ex;
        fixedLocalY = -piv.y() * ey;
        break;
      case GizmoHandle2d::TC:
        fixedLocalX = 0.0f;
        fixedLocalY = (1.0f - piv.y()) * ey;
        break;
      case GizmoHandle2d::BC:
        fixedLocalX = 0.0f;
        fixedLocalY = -piv.y() * ey;
        break;
      case GizmoHandle2d::ML:
        fixedLocalX = (1.0f - piv.x()) * ex;
        fixedLocalY = 0.0f;
        break;
      case GizmoHandle2d::MR:
        fixedLocalX = -piv.x() * ex;
        fixedLocalY = 0.0f;
        break;
      default:
        break;
      }

      QPointF fixedCanvas = QPointF(pos.x(), pos.y()) +
                            rotatePoint({fixedLocalX, fixedLocalY}, rot);
      _resizeFixedCanvas = fixedCanvas;

      grabMouse();
      setKeepMouseGrab(true);
      e->accept();
      return;
    }

    if (gizmoHit == GizmoHandle2d::Body && _selectedNode) {
      // Move
      QPointF canvasPos = viewportToCanvas(vp);
      _movingNode = true;
      _moveDragStartMouse = canvasPos;
      _moveDragStartNodePos =
          QPointF(_selectedNode->position().x(), _selectedNode->position().y());
      grabMouse();
      setKeepMouseGrab(true);
      e->accept();
      return;
    }

    // No gizmo hit: try to select a new node
    QPointF canvasPos = viewportToCanvas(vp);
    PhNode2d *hit = hitTest(canvasPos);

    if (hit != _selectedNode) {
      _selectedNode = hit;
      emit nodeSelected(_selectedNode);
      update();
    }

    if (_selectedNode) {
      _movingNode = true;
      _moveDragStartMouse = canvasPos;
      _moveDragStartNodePos =
          QPointF(_selectedNode->position().x(), _selectedNode->position().y());
      grabMouse();
      setKeepMouseGrab(true);
    }
    e->accept();
  }
}

void PhScene2dView::mouseMoveEvent(QMouseEvent *e) {
  auto *es = PhEngine::getInstance().getSubsystem<PhEventServer>();
  if (es)
    es->pushEvent(_scene, PhMouseMoveEvent{
                              .x = static_cast<float>(e->position().x()),
                              .y = static_cast<float>(e->position().y()),
                              .dx = 0.0f,
                              .dy = 0.0f,
                          });

  if (_panning) {
    QPointF delta = e->position() - _panStartMouse;
    _viewOffset = _panStartOffset + delta;
    emit viewChanged();
    e->accept();
    update();
    return;
  }

  if (_rotatingNode && _selectedNode) {
    QPointF canvasPos = viewportToCanvas(e->position());
    QPointF delta = canvasPos - _rotatePivotCanvas;
    float angle = std::atan2(static_cast<float>(delta.y()),
                             static_cast<float>(delta.x())) *
                  180.0f / static_cast<float>(M_PI);
    float newRot = _rotateDragStartNodeRot + (angle - _rotateDragStartAngle);
    _selectedNode->setRotation(newRot);
    e->accept();
    update();
    return;
  }

  if (_resizeHandle != GizmoHandle2d::None && _selectedNode) {
    QPointF canvasPos = viewportToCanvas(e->position());
    applyResize(canvasPos);
    e->accept();
    update();
    return;
  }

  if (_movingNode && _selectedNode) {
    QPointF canvasPos = viewportToCanvas(e->position());
    QPointF delta = canvasPos - _moveDragStartMouse;
    _selectedNode->setPosition(
        PhVector2f(static_cast<float>(_moveDragStartNodePos.x() + delta.x()),
                   static_cast<float>(_moveDragStartNodePos.y() + delta.y())));
    e->accept();
    update();
  }
}

void PhScene2dView::mouseReleaseEvent(QMouseEvent *e) {
  auto *es = PhEngine::getInstance().getSubsystem<PhEventServer>();
  if (es)
    es->pushEvent(_scene, PhInputTranslator::toPhMouseButtonEvent(
                              e, PhMouseButtonEvent::Action::Release));

  auto &engine = PhEngine::getInstance();
  auto *cs = engine.getSubsystem<PhCommandServer>();

  if (_panning) {
    _panning = false;
    setKeepMouseGrab(false);
    ungrabMouse();
    e->accept();
    return;
  }

  if (_rotatingNode && _selectedNode) {
    _rotatingNode = false;
    setKeepMouseGrab(false);
    ungrabMouse();
    float finalRot = _selectedNode->rotation();
    _selectedNode->setRotation(_rotateDragStartNodeRot);
    if (cs)
      cs->execute(
          std::make_unique<PhSetRotation2dCommand>(_selectedNode, finalRot));
    e->accept();
    return;
  }

  if (_resizeHandle != GizmoHandle2d::None && _selectedNode) {
    GizmoHandle2d handle = _resizeHandle;
    _resizeHandle = GizmoHandle2d::None;
    setKeepMouseGrab(false);
    ungrabMouse();
    (void)handle;
    PhVector2f finalSize = _selectedNode->size();
    PhVector2f finalPos = _selectedNode->position();
    _selectedNode->setSize(_resizeDragStartSize);
    _selectedNode->setPosition(_resizeDragStartPos);
    if (cs)
      cs->execute(std::make_unique<PhResizeNode2dCommand>(_selectedNode,
                                                          finalSize, finalPos));
    e->accept();
    return;
  }

  if (_movingNode && _selectedNode) {
    _movingNode = false;
    setKeepMouseGrab(false);
    ungrabMouse();
    PhVector2f finalPos = _selectedNode->position();
    _selectedNode->setPosition(
        PhVector2f(static_cast<float>(_moveDragStartNodePos.x()),
                   static_cast<float>(_moveDragStartNodePos.y())));
    if (cs)
      cs->execute(
          std::make_unique<PhSetPosition2dCommand>(_selectedNode, finalPos));
    e->accept();
  }
}

void PhScene2dView::hoverMoveEvent(QHoverEvent *e) {
  GizmoHandle2d handle = hitTestGizmo(e->position());
  setCursor(cursorForHandle(handle));
}

void PhScene2dView::wheelEvent(QWheelEvent *e) {
  auto *es = PhEngine::getInstance().getSubsystem<PhEventServer>();
  if (es)
    es->pushEvent(_scene, PhInputTranslator::toPhMouseScrollEvent(e));

  float delta = e->angleDelta().y() > 0 ? 1.1f : (1.0f / 1.1f);
  float newZoom = std::clamp(_viewZoom * delta, 0.05f, 32.0f);
  float ratio = newZoom / _viewZoom;
  _viewOffset = {_viewOffset.x() * ratio, _viewOffset.y() * ratio};
  _viewZoom = newZoom;
  emit viewChanged();
  e->accept();
  update();
}

void PhScene2dView::dropAsset(const QString &assetPath, qreal vpX, qreal vpY) {
  if (!_scene)
    return;

  auto &engine = PhEngine::getInstance();
  auto *as = engine.getSubsystem<PhAssetServer>();
  if (!as)
    return;

  const PhAsset *asset = as->getByPath(assetPath.toStdString());
  if (!asset)
    return;

  std::string sourcePath = PhAssetServer::resolveSource(*asset);

  auto image = std::make_shared<PhImage>();
  if (!image->load(sourcePath.c_str()) || !image->isValid())
    return;

  auto texture = std::make_shared<PhImageTexture>();
  texture->setImage(image);

  QPointF canvasPos = viewportToCanvas(QPointF(vpX, vpY));

  std::string nodeName = QFileInfo(assetPath).completeBaseName().toStdString();
  auto *node = new PhNode2d(nodeName);
  node->setPosition(PhVector2f(static_cast<float>(canvasPos.x()),
                               static_cast<float>(canvasPos.y())));
  node->setSize(PhVector2f(static_cast<float>(image->width()),
                           static_cast<float>(image->height())));

  auto sprite = std::make_shared<PhSpriteRendererComponent2d>();
  sprite->setOwnedTexture(texture);
  sprite->setTextureAssetPath(assetPath.toStdString());
  node->addComponent(sprite);

  _scene->getRootNode()->addChild(node);

  if (_scene->getSceneState() == PhScene::SceneState::Running)
    node->start();

  setSelectedNode(node);
  emit nodeSelected(node);
  update();
}

void PhScene2dView::invalidateSceneGraph() {
  _sceneNode = nullptr;
  _gizmoSGNode = nullptr;
}

void PhScene2dView::releaseResources() {
  _sceneNode = nullptr;
  _gizmoSGNode = nullptr;
}

// ---- PhScene2dViewNode ----

PhScene2dView::PhScene2dViewNode::PhScene2dViewNode(QQuickItem *item)
    : _item(item), _window(item->window()) {}

PhScene2dView::PhScene2dViewNode::~PhScene2dViewNode() {
  if (_qsgTexture) {
    delete _qsgTexture;
    _qsgTexture = nullptr;
  }
}

QSGTexture *PhScene2dView::PhScene2dViewNode::texture() const {
  return QSGSimpleTextureNode::texture();
}

void PhScene2dView::PhScene2dViewNode::setScene(PhScene2d *scene) {
  _scene2d = scene;
}

void PhScene2dView::PhScene2dViewNode::sync(const QRectF &canvasRect,
                                            float /*zoom*/,
                                            const QPointF & /*offset*/) {
  _canvasRect = canvasRect;

  if (!_scene2d)
    return;

  int cw = _scene2d->getCanvasWidth();
  int ch = _scene2d->getCanvasHeight();
  _sceneRenderer.setClearColor(_scene2d->getClearColor());
  _sceneRenderer.setSize(cw, ch);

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

  setRect(_canvasRect);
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
      if (_qsgTexture)
        delete _qsgTexture;
      _qsgTexture =
          _window->createTextureFromImage(qimg, QQuickWindow::TextureIsOpaque);
      setTexture(_qsgTexture);
      setRect(_canvasRect);
    }
  }
}

// ---- PhGizmoSGNode ----

static QSGGeometryNode *makeGeometryNode(int vertexCount,
                                         QSGGeometry::DrawingMode mode,
                                         const QColor &color,
                                         float lineWidth = 1.5f) {
  auto *geom =
      new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), vertexCount);
  geom->setDrawingMode(mode);
  geom->setLineWidth(lineWidth);
  auto *mat = new QSGFlatColorMaterial;
  mat->setColor(color);
  auto *node = new QSGGeometryNode;
  node->setGeometry(geom);
  node->setFlag(QSGNode::OwnsGeometry);
  node->setMaterial(mat);
  node->setFlag(QSGNode::OwnsMaterial);
  return node;
}

PhScene2dView::PhGizmoSGNode::PhGizmoSGNode() {
  // 4 border lines + 1 rot line + 16 rot handle segments = 21 lines = 42
  // vertices
  _lineNode = makeGeometryNode(42, QSGGeometry::DrawLines,
                               QColor(255, 255, 255, 210), 1.5f);
  // 8 corner/edge handles = 8 * 6 = 48 fill vertices
  _fillNode = makeGeometryNode(48, QSGGeometry::DrawTriangles,
                               QColor(255, 255, 255, 230));
  appendChildNode(_lineNode);
  appendChildNode(_fillNode);
}

void PhScene2dView::PhGizmoSGNode::sync(const GizmoHandlePositions &h) {
  if (!h.valid) {
    // Clear geometry so nothing is drawn
    _lineNode->geometry()->allocate(0);
    _lineNode->markDirty(QSGNode::DirtyGeometry);
    _fillNode->geometry()->allocate(0);
    _fillNode->markDirty(QSGNode::DirtyGeometry);
    return;
  }
  updateLines(h);
  updateFills(h);
}

void PhScene2dView::PhGizmoSGNode::updateLines(const GizmoHandlePositions &h) {
  constexpr int kCircleSegments = 16;
  constexpr int kLineCount = 4 + 1 + kCircleSegments;

  QSGGeometry *geom = _lineNode->geometry();
  geom->allocate(kLineCount * 2);
  auto *v = geom->vertexDataAsPoint2D();

  int vi = 0;
  auto addLine = [&](const QPointF &a, const QPointF &b) {
    v[vi++].set(static_cast<float>(a.x()), static_cast<float>(a.y()));
    v[vi++].set(static_cast<float>(b.x()), static_cast<float>(b.y()));
  };

  // Border rectangle
  addLine(h.tl, h.tr);
  addLine(h.tr, h.br);
  addLine(h.br, h.bl);
  addLine(h.bl, h.tl);

  // Rotation handle stem line (h.bc is the visually-top edge in Y-up canvas)
  addLine(h.bc, h.rotHandle);

  // Rotation handle circle
  for (int i = 0; i < kCircleSegments; ++i) {
    float a0 = 2.0f * static_cast<float>(M_PI) * i / kCircleSegments;
    float a1 = 2.0f * static_cast<float>(M_PI) * (i + 1) / kCircleSegments;
    QPointF p0(h.rotHandle.x() + kRotHandleRadius * std::cos(a0),
               h.rotHandle.y() + kRotHandleRadius * std::sin(a0));
    QPointF p1(h.rotHandle.x() + kRotHandleRadius * std::cos(a1),
               h.rotHandle.y() + kRotHandleRadius * std::sin(a1));
    addLine(p0, p1);
  }

  _lineNode->markDirty(QSGNode::DirtyGeometry);
}

void PhScene2dView::PhGizmoSGNode::updateFills(const GizmoHandlePositions &h) {
  constexpr float hs = kHandleSize;
  constexpr int kHandleCount = 8;
  constexpr int kVertsPerHandle = 6;

  QSGGeometry *geom = _fillNode->geometry();
  geom->allocate(kHandleCount * kVertsPerHandle);
  auto *v = geom->vertexDataAsPoint2D();

  int vi = 0;
  const QPointF handles[] = {h.tl, h.tc, h.tr, h.ml, h.mr, h.bl, h.bc, h.br};

  for (const auto &p : handles) {
    float x = static_cast<float>(p.x());
    float y = static_cast<float>(p.y());
    // Two triangles forming a square
    v[vi++].set(x - hs, y - hs);
    v[vi++].set(x + hs, y - hs);
    v[vi++].set(x - hs, y + hs);
    v[vi++].set(x + hs, y - hs);
    v[vi++].set(x + hs, y + hs);
    v[vi++].set(x - hs, y + hs);
  }

  _fillNode->markDirty(QSGNode::DirtyGeometry);
}

// ---- QML registration ----

static void registerQmlTypes_PhScene2dView() {
  qmlRegisterType<PhScene2dView>("Phantom", 1, 0, "PhScene2dView");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhScene2dView)

#include "PhScene2dView.moc"
