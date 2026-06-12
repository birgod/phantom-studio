#include "PhSceneView.hpp"
#include "PhInputTranslator.hpp"
#include <PhEngine.hpp>
#include <PhGpuServer.hpp>
#include <QMouseEvent>
#include <QQuickWindow>
#include <QWheelEvent>

bool PhSceneView::hasGpuDevice() {
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  return gs && gs->getDevice();
}

Qt::CursorShape PhSceneView::toQtCursor(PhCursorShape shape) {
  switch (shape) {
  case PhCursorShape::Move:
    return Qt::SizeAllCursor;
  case PhCursorShape::Rotate:
    return Qt::CrossCursor;
  case PhCursorShape::ResizeNWSE:
    return Qt::SizeFDiagCursor;
  case PhCursorShape::ResizeNESW:
    return Qt::SizeBDiagCursor;
  case PhCursorShape::ResizeH:
    return Qt::SizeHorCursor;
  case PhCursorShape::ResizeV:
    return Qt::SizeVerCursor;
  case PhCursorShape::Default:
  default:
    return Qt::ArrowCursor;
  }
}

PhSceneView::PhSceneView(QQuickItem *parent) : QQuickItem(parent) {
  setFlag(QQuickItem::ItemHasContents, true);
  setAcceptedMouseButtons(Qt::AllButtons);
  setAcceptHoverEvents(true);
  connect(this, &QQuickItem::windowChanged, this,
          &PhSceneView::handleWindowChanged);
}

// Do not invalidate the scene graph here: releaseResources() dispatches to the
// pure-virtual doInvalidateSceneGraph(), whose derived override is already gone
// by the time the base destructor runs (pure virtual call). The QSG node tree
// is owned by Qt and torn down on the render thread, so no cleanup is needed.
PhSceneView::~PhSceneView() = default;

void PhSceneView::setScene(PhScene *scene) {
  _scene = scene;
  update();
}

void PhSceneView::handleWindowChanged(QQuickWindow *window) {
  if (!window)
    return;
  connect(window, &QQuickWindow::beforeSynchronizing, this,
          &PhSceneView::handleBeforeSynchronizing, Qt::DirectConnection);
  connect(window, &QQuickWindow::beforeRendering, this,
          &PhSceneView::handleBeforeRendering, Qt::DirectConnection);
  connect(window, &QQuickWindow::sceneGraphInvalidated, this,
          &PhSceneView::invalidateSceneGraph, Qt::DirectConnection);
}

void PhSceneView::handleBeforeSynchronizing() {}

void PhSceneView::handleBeforeRendering() {
  if (!hasGpuDevice())
    return;
  onPreRender();
  window()->beginExternalCommands();
  doRender();
  window()->endExternalCommands();
  update();
  window()->update();
}

QSGNode *PhSceneView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) {
  if (!hasGpuDevice())
    return oldNode;
  const QSize size = boundingRect().size().toSize();
  if (size.width() <= 0 || size.height() <= 0) {
    doInvalidateSceneGraph();
    delete oldNode;
    return nullptr;
  }
  if (_scene)
    _scene->flushPendingDeletions();
  return doUpdatePaintNode(oldNode);
}

void PhSceneView::geometryChange(const QRectF &newGeometry,
                                 const QRectF &oldGeometry) {
  QQuickItem::geometryChange(newGeometry, oldGeometry);
  if (newGeometry.size() != oldGeometry.size()) {
    onViewportResized(static_cast<uint32_t>(newGeometry.width()),
                      static_cast<uint32_t>(newGeometry.height()));
    update();
  }
}

void PhSceneView::mousePressEvent(QMouseEvent *e) {
  bool consumed = false;
  if (_scene)
    consumed = _scene->dispatchEvent(PhInputTranslator::toPhMouseButtonEvent(
        e, PhMouseButtonEvent::Action::Press));
  onAfterMousePress(e, consumed);
  grabMouse();
  setKeepMouseGrab(true);
  e->accept();
  update();
}

void PhSceneView::mouseMoveEvent(QMouseEvent *e) {
  if (_scene)
    _scene->dispatchEvent(PhMouseMoveEvent{
        .x = static_cast<float>(e->position().x()),
        .y = static_cast<float>(e->position().y()),
        .dx = 0.0f,
        .dy = 0.0f,
        .modifiers = PhInputTranslator::toPhModifiers(e->modifiers())});
  onAfterMouseMove(e);
  e->accept();
  update();
}

void PhSceneView::mouseReleaseEvent(QMouseEvent *e) {
  if (_scene)
    _scene->dispatchEvent(PhInputTranslator::toPhMouseButtonEvent(
        e, PhMouseButtonEvent::Action::Release));
  onAfterMouseRelease(e);
  if (e->buttons() == Qt::NoButton) {
    setKeepMouseGrab(false);
    ungrabMouse();
  }
  e->accept();
  update();
}

void PhSceneView::hoverEnterEvent(QHoverEvent *) { onHoverEntered(); }
void PhSceneView::hoverLeaveEvent(QHoverEvent *) { onHoverLeft(); }

void PhSceneView::hoverMoveEvent(QHoverEvent *e) {
  if (_scene)
    _scene->dispatchEvent(PhMouseMoveEvent{
        .x = static_cast<float>(e->position().x()),
        .y = static_cast<float>(e->position().y()),
        .dx = 0.0f,
        .dy = 0.0f,
        .modifiers = PhInputTranslator::toPhModifiers(e->modifiers())});
  onHoverMoved(e->position().x(), e->position().y());
  update();
}

void PhSceneView::wheelEvent(QWheelEvent *e) {
  if (_scene) {
    _scene->dispatchEvent(PhInputTranslator::toPhMouseScrollEvent(e));
    e->accept();
  }
  onAfterWheelScroll();
  if (e->isAccepted())
    update();
}

void PhSceneView::invalidateSceneGraph() { doInvalidateSceneGraph(); }
void PhSceneView::releaseResources() { doInvalidateSceneGraph(); }
