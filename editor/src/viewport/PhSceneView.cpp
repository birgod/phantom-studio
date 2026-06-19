#include "PhSceneView.hpp"
#include "PhInputTranslator.hpp"
#include <PhEngine.hpp>
#include <PhGpuServer.hpp>
#include <PhSceneRuntime.hpp>
#include <QMouseEvent>
#include <QPointer>
#include <QQuickWindow>
#include <QWheelEvent>
#include <atomic>

namespace {
std::atomic<uint64_t> nextViewportId{1};
}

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
  _viewportId = nextViewportId.fetch_add(1, std::memory_order_relaxed);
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
  if (!scene && _runtime)
    _runtime->removeRenderRequest(_viewportId);
  _scene = scene;
  _sceneId = scene ? scene->getId() : std::string{};
  if (!scene)
    _runtime.reset();
  update();
}

void PhSceneView::setRuntime(std::shared_ptr<PhSceneRuntime> runtime) {
  if (_runtime && _runtime != runtime)
    _runtime->removeRenderRequest(_viewportId);
  _runtime = std::move(runtime);
  onRuntimeChanged();
}

void PhSceneView::postSceneTask(std::function<void(PhScene &)> task) {
  if (_runtime)
    _runtime->postTask(std::move(task));
}

bool PhSceneView::runSceneTask(std::function<void(PhScene &)> task) {
  if (!task)
    return false;
  if (_runtime) {
    if (_runtime->isThreaded()) {
      _runtime->postTask(std::move(task));
      return false;
    }
    _runtime->postTask(std::move(task));
    _runtime->tick();
    return true;
  }
  if (!_scene)
    return false;
  task(*_scene);
  return true;
}

void PhSceneView::setRuntimeRenderRequest(PhSceneRenderRequest request) {
  if (!_runtime)
    return;
  request.viewportId = _viewportId;
  _runtime->setRenderRequest(std::move(request));
}

std::shared_ptr<const PhSceneRenderFrame>
PhSceneView::latestRuntimeFrame() const {
  return _runtime ? _runtime->latestFrame(_viewportId) : nullptr;
}

void PhSceneView::postViewportEvent(PhEvent event,
                                    std::function<void(bool)> completion) {
  if (!_runtime || _sceneId.empty()) {
    if (completion)
      completion(false);
    return;
  }

  PhEventEnvelope envelope{
      .source = PhEventSource::Qt,
      .target =
          {
              .kind = PhEventTargetKind::Viewport,
              .ownerId = _sceneId,
              .viewportId = _viewportId,
          },
      .event = std::move(event),
  };
  QPointer<PhSceneView> view(this);
  _runtime->postTask(
      [view, envelope = std::move(envelope),
       completion = std::move(completion)](PhScene &scene) mutable {
        const bool consumed = scene.dispatchEvent(envelope);
        if (!completion || !view)
          return;
        QMetaObject::invokeMethod(
            view,
            [view, completion = std::move(completion), consumed]() mutable {
              if (view)
                completion(consumed);
            },
            Qt::QueuedConnection);
      });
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
  doRender();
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
  const auto event = PhInputTranslator::toPhMouseButtonEvent(
      e, PhMouseButtonEvent::Action::Press);
  postViewportEvent(event, [this, event](bool consumed) {
    onAfterMousePress(event, consumed);
  });
  grabMouse();
  setKeepMouseGrab(true);
  e->accept();
  update();
}

void PhSceneView::mouseMoveEvent(QMouseEvent *e) {
  postViewportEvent(
      PhMouseMoveEvent{.x = static_cast<float>(e->position().x()),
                       .y = static_cast<float>(e->position().y()),
                       .dx = 0.0f,
                       .dy = 0.0f,
                       .modifiers =
                           PhInputTranslator::toPhModifiers(e->modifiers())},
      [this](bool) { onAfterMouseMove(); });
  e->accept();
  update();
}

void PhSceneView::mouseReleaseEvent(QMouseEvent *e) {
  const auto event = PhInputTranslator::toPhMouseButtonEvent(
      e, PhMouseButtonEvent::Action::Release);
  postViewportEvent(event, [this, event](bool) { onAfterMouseRelease(event); });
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
  const float x = static_cast<float>(e->position().x());
  const float y = static_cast<float>(e->position().y());
  postViewportEvent(
      PhMouseMoveEvent{.x = x,
                       .y = y,
                       .dx = 0.0f,
                       .dy = 0.0f,
                       .modifiers =
                           PhInputTranslator::toPhModifiers(e->modifiers())},
      [this, x, y](bool) { onHoverMoved(x, y); });
  update();
}

void PhSceneView::wheelEvent(QWheelEvent *e) {
  if (_scene) {
    postViewportEvent(PhInputTranslator::toPhMouseScrollEvent(e),
                      [this](bool) { onAfterWheelScroll(); });
    e->accept();
  }
  if (e->isAccepted())
    update();
}

void PhSceneView::invalidateSceneGraph() { doInvalidateSceneGraph(); }
void PhSceneView::releaseResources() { doInvalidateSceneGraph(); }
