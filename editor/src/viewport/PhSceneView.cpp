#include "PhSceneView.hpp"
#include "PhInputTranslator.hpp"
#include <PhEngine.hpp>
#include <PhGpuServer.hpp>
#include <PhSceneRuntime.hpp>
#include <QMouseEvent>
#include <QPointer>
#include <QQuickWindow>
#include <QTimer>
#include <QWheelEvent>
#include <atomic>

namespace {
std::atomic<uint64_t> nextViewportId{1};

std::function<void(PhScene &)>
sceneIdGuardedTask(std::string sceneId, std::function<void(PhScene &)> task) {
  return [sceneId = std::move(sceneId),
          task = std::move(task)](PhScene &scene) mutable {
    if (sceneId.empty() || scene.getId() != sceneId)
      return;
    task(scene);
  };
}
} // namespace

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

  // Frames are counted on the render thread; sample the count on a fixed window
  // here to produce a stable, properly averaged rate.
  _lastSampleTime = std::chrono::steady_clock::now();
  _fpsTimer = new QTimer(this);
  _fpsTimer->setInterval(500);
  connect(_fpsTimer, &QTimer::timeout, this, &PhSceneView::sampleRenderFps);
  _fpsTimer->start();
}

// Do not invalidate the scene graph here: releaseResources() dispatches to the
// pure-virtual doInvalidateSceneGraph(), whose derived override is already gone
// by the time the base destructor runs (pure virtual call). The QSG node tree
// is owned by Qt and torn down on the render thread, so no cleanup is needed.
PhSceneView::~PhSceneView() = default;

void PhSceneView::clearScene() { setSceneId({}); }

void PhSceneView::setSceneId(std::string sceneId) {
  if (sceneId.empty() && _runtime)
    _runtime->removeRenderRequest(_viewportId);
  _sceneId = std::move(sceneId);
  if (_sceneId.empty())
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
  if (!_runtime || _sceneId.empty() || !task)
    return;
  _runtime->postTask(sceneIdGuardedTask(_sceneId, std::move(task)));
}

bool PhSceneView::runSceneTask(std::function<void(PhScene &)> task) {
  if (!_runtime || _sceneId.empty() || !task)
    return false;

  _runtime->postTask(sceneIdGuardedTask(_sceneId, std::move(task)));
  // Threaded runtimes drain themselves; non-threaded callers need an immediate
  // safe-point drain to keep the existing synchronous behavior.
  if (_runtime->isThreaded())
    return false;
  _runtime->flush();
  return true;
}

void PhSceneView::setRuntimeRenderRequest(PhSceneRenderRequest request) {
  if (!_runtime || _sceneId.empty())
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
  const std::string sceneId = _sceneId;
  QPointer<PhSceneView> view(this);
  _runtime->postTask(
      [view, sceneId = std::move(sceneId), envelope = std::move(envelope),
       completion = std::move(completion)](PhScene &scene) mutable {
        bool consumed = false;
        if (scene.getId() == sceneId)
          consumed = scene.dispatchEvent(envelope);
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
  _frameCount.fetch_add(1, std::memory_order_relaxed);
  update();
  window()->update();
}

void PhSceneView::sampleRenderFps() {
  const auto now = std::chrono::steady_clock::now();
  const double elapsed =
      std::chrono::duration<double>(now - _lastSampleTime).count();
  _lastSampleTime = now;

  const uint32_t frames = _frameCount.exchange(0, std::memory_order_relaxed);
  if (elapsed <= 0.0)
    return;

  const float windowed = static_cast<float>(frames / elapsed);
  // Light smoothing across windows to settle the last displayed digit.
  const float prev = _renderFps.load(std::memory_order_relaxed);
  const float smoothed = prev > 0.0f ? prev * 0.6f + windowed * 0.4f : windowed;
  _renderFps.store(smoothed, std::memory_order_relaxed);
  emit renderFpsChanged();
  // The runtime owns the scene rate; just re-notify so QML re-reads it.
  emit sceneFpsChanged();
}

float PhSceneView::sceneFps() const {
  return _runtime ? _runtime->getCurrentFPS() : 0.0f;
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
  if (hasScene()) {
    postViewportEvent(PhInputTranslator::toPhMouseScrollEvent(e),
                      [this](bool) { onAfterWheelScroll(); });
    e->accept();
  }
  if (e->isAccepted())
    update();
}

void PhSceneView::invalidateSceneGraph() { doInvalidateSceneGraph(); }
void PhSceneView::releaseResources() { doInvalidateSceneGraph(); }
