#include "viewport/PhSceneView.hpp"

#include "PhEditor.hpp"
#include "common/PhAddObjectMenu.hpp"
#include "common/PhDragItem.hpp"
#include "common/PhSelectionEdits.hpp"
#include "viewport/PhInputTranslator.hpp"
#include "viewport/PhSceneFrameNode.hpp"
#include <PhEngine.hpp>
#include <gpu/PhGpuServer.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <QCursor>
#include <QGuiApplication>
#include <QMenu>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPointer>
#include <QQuickWindow>
#include <QTimer>
#include <QWheelEvent>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <span>
#include <utility>

namespace {
std::atomic<uint64_t> nextViewportId{1};

// How long a view keeps its size before it is taken to have been resized, and
// the longest it waits for a picture that may never come.
constexpr std::chrono::milliseconds kResizeRest{150};
constexpr std::chrono::milliseconds kPictureWait{1000};
// One that takes longer is too much for the GPU while the view is resized.
constexpr std::chrono::milliseconds kSlowPicture{200};

std::function<void(PhScene &)>
sceneIdGuardedTask(std::string sceneId, std::function<void(PhScene &)> task) {
  return [sceneId = std::move(sceneId),
          task = std::move(task)](PhScene &scene) mutable {
    if (sceneId.empty() || scene.id() != sceneId)
      return;
    task(scene);
  };
}
} // namespace

bool PhSceneView::hasGpuDevice() {
  auto *gs = PhEditor::engine().findSubsystem<PhGpuServer>();
  return gs && gs->device();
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

  // Drives hidden-view detection (frame count) and refreshes the QML bindings.
  _fpsTimer = new QTimer(this);
  _fpsTimer->setInterval(500);
  connect(_fpsTimer, &QTimer::timeout, this, &PhSceneView::sampleVisibility);
  _fpsTimer->start();

  _sizeTimer = new QTimer(this);
  _sizeTimer->setSingleShot(true);
  _sizeTimer->setTimerType(Qt::PreciseTimer);
  connect(_sizeTimer, &QTimer::timeout, this, &PhSceneView::followSize);

  // The view draws when the runtime has something new, not continuously. A
  // QQuickWidget redraw re-composites and presents the whole top-level window,
  // so a view that re-rendered after every frame kept a 4K editor presenting
  // at the display rate even with the scene standing still -- and where the
  // window sits on a screen driven by another GPU than the one rendering it,
  // every one of those presents is also copied across adapters. It looks when
  // the engine has stepped: a scene's step wakes it once its pictures and its
  // object directory are out.
  connect(&PhEditor::instance(), &PhEditor::engineUpdated, this,
          &PhSceneView::pollRuntimeFrame);
}

void PhSceneView::requestRender() {
  if (_renderOwedSince.time_since_epoch().count() == 0)
    _renderOwedSince = std::chrono::steady_clock::now();
  update();
}

void PhSceneView::pollRuntimeFrame() {
  if (_runtime && !_sceneId.empty()) {
    auto directory = _runtime->latestObjectDirectory();
    if (directory && directory != _objectDirectory) {
      _objectDirectory = std::move(directory);
      onObjectDirectoryChanged(*_objectDirectory);
    }
  }
  if (!_renderingActive)
    return;
  const auto frame = latestRuntimeFrame();
  if (!frame || frame->frameIndex == _requestedFrameIndex)
    return;
  _requestedFrameIndex = frame->frameIndex;
  requestRender();
}

// Do not invalidate the scene graph here: releaseResources() dispatches to the
// pure-virtual doInvalidateSceneGraph(), whose derived override is already gone
// by the time the base destructor runs (pure virtual call). The QSG node tree
// is owned by Qt and torn down on the render thread, so no cleanup is needed.
PhSceneView::~PhSceneView() {
  setInputCaptured(false);
  // An override cursor outlives whoever set it.
  if (_navDragging)
    QGuiApplication::restoreOverrideCursor();
}

void PhSceneView::clearScene() { setSceneId({}); }

void PhSceneView::setSceneId(std::string sceneId) {
  if (sceneId.empty() && _runtime)
    _runtime->removeRenderRequest(_viewportId);
  const bool isAnother = _sceneId != sceneId;
  _sceneId = std::move(sceneId);
  _objectDirectory.reset();
  if (_sceneId.empty())
    _runtime.reset();
  resetPointerMoveCoalescing();
  update();
  if (isAnother)
    emit sceneIdChanged();
}

void PhSceneView::setRuntime(std::shared_ptr<PhSceneRuntime> runtime) {
  if (_runtime && _runtime != runtime)
    _runtime->removeRenderRequest(_viewportId);
  _runtime = std::move(runtime);
  _objectDirectory.reset();
  onRuntimeChanged();
}

void PhSceneView::postSceneTask(std::function<void(PhScene &)> task) {
  if (!_runtime || _sceneId.empty() || !task)
    return;
  _runtime->postTask(sceneIdGuardedTask(_sceneId, std::move(task)));
}

void PhSceneView::askScene(std::function<void(PhScene &)> question) {
  if (question)
    postSceneLook([question = std::move(question)](PhScene &scene) {
      question(scene);
      return false;
    });
}

void PhSceneView::postSceneLook(std::function<bool(PhScene &)> look) {
  if (!_runtime || _sceneId.empty() || !look)
    return;
  _runtime->postLook(
      [sceneId = _sceneId, look = std::move(look)](PhScene &scene) {
        return scene.id() == sceneId && look(scene);
      });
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

bool PhSceneView::runSceneTask(std::function<void(PhScene &)> task,
                               std::function<void()> afterPublish) {
  if (!_runtime || _sceneId.empty() || !task)
    return false;
  QPointer<PhSceneView> view(this);
  _runtime->postTask(sceneIdGuardedTask(_sceneId, std::move(task)),
                     [view, afterPublish = std::move(afterPublish)] {
                       QMetaObject::invokeMethod(
                           view.data(),
                           [view, afterPublish] {
                             if (view && afterPublish)
                               afterPublish();
                           },
                           Qt::QueuedConnection);
                     });
  if (_runtime->isThreaded())
    return false;
  _runtime->flush();
  return true;
}

void PhSceneView::setRuntimeRenderRequest(PhSceneRenderRequest request) {
  if (!_runtime || _sceneId.empty())
    return;
  request.viewportId = _viewportId;
  // A hidden view must not drive scene rendering, regardless of what the
  // derived viewport requests.
  if (!_renderingActive)
    request.enabled = false;
  // Every view is drawn into textures of its own when it can be, whatever it
  // is a view of: the request says what to draw, this says where.
  if (request.enabled && request.canvasId.empty())
    request.sharedTargets =
        sharedTargetsFor(QSize(request.width, request.height));
  _runtime->setRenderRequest(std::move(request));
}

std::shared_ptr<PhGpuSharedSwapchain>
PhSceneView::sharedTargetsFor(const QSize &pixelSize) {
  if (!_surfaceDevice || pixelSize.isEmpty())
    return nullptr;
  if (_surface && _surface->swapchain()->rejected()) {
    // The engine's device could not open them, and will not be able to open
    // the next ones either. Every view is sent pixels from here on.
    PhSharedFrameSurface::noteEngineRefused();
    _surface.reset();
    return nullptr;
  }
  if (!_surface || _surface->size() != pixelSize) {
    // The old ones are let go of here; the node keeps them until it has a
    // picture in the new ones to show instead.
    _surface = PhSharedFrameSurface::create(_surfaceDevice, pixelSize);
    if (!_surface)
      return nullptr;
  }
  return _surface->swapchain();
}

void PhSceneView::setRenderingActive(bool active) {
  if (_renderingActive == active)
    return;
  _renderingActive = active;
  // Re-send the request so it is disabled (paused) or restored (resumed); the
  // derived view rebuilds the real request, which setRuntimeRenderRequest
  // gates.
  refreshRenderRequest();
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

  std::function<size_t()> feedback;
  if (std::holds_alternative<PhMouseMoveEvent>(event))
    feedback = pointerFeedback();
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
  _runtime->postLook(
      [view, sceneId = std::move(sceneId), envelope = std::move(envelope),
       feedback = std::move(feedback),
       completion = std::move(completion)](PhScene &scene) mutable {
        bool consumed = false;
        bool isChanged = false;
        if (scene.id() == sceneId) {
          const size_t before = feedback ? feedback() : 0;
          consumed = scene.dispatchEvent(envelope);
          isChanged = !feedback || consumed || feedback() != before;
        }
        if (!completion || !view)
          return isChanged;
        QMetaObject::invokeMethod(
            view,
            [view, completion = std::move(completion), consumed]() mutable {
              if (view)
                completion(consumed);
            },
            Qt::QueuedConnection);
        return isChanged;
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
}

void PhSceneView::sampleVisibility() {
  const uint32_t frames = _frameCount.exchange(0, std::memory_order_relaxed);
  const auto now = std::chrono::steady_clock::now();

  // Asked to draw and still not drawn a while later => the view is hidden
  // (e.g. tabbed behind), so pause its scene rendering. A view with nothing
  // new to draw is merely idle and keeps its state.
  if (frames > 0) {
    _renderOwedSince = {};
    setRenderingActive(true);
  } else if (_renderOwedSince.time_since_epoch().count() != 0 &&
             now - _renderOwedSince > std::chrono::milliseconds(250)) {
    setRenderingActive(false);
  }
  // A paused view produces no frames to wake it, so probe: Qt draws it only
  // if it is shown, and that resumes it on the next sample.
  if (!_renderingActive)
    requestRender();

  // Refresh the QML binding (the scene rate is owned by the runtime and read
  // on demand).
  emit sceneFpsChanged();
}

float PhSceneView::sceneFps() const {
  return _runtime ? _runtime->currentFPS() : 0.0f;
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
  // The first time the view is drawn is the first time there is a device to
  // make its textures on. The request went out without them; send it again.
  if (!_surfaceDevice && !_sharingUnavailable &&
      !PhSharedFrameSurface::engineRefuses()) {
    _surfaceDevice = PhSharedFrameSurface::deviceOf(window());
    if (_surfaceDevice)
      refreshRenderRequest();
    else
      _sharingUnavailable =
          true; // not a renderer that shares: do not ask again
  }
  return doUpdatePaintNode(oldNode);
}

void PhSceneView::geometryChange(const QRectF &newGeometry,
                                 const QRectF &oldGeometry) {
  QQuickItem::geometryChange(newGeometry, oldGeometry);
  if (newGeometry.size() != oldGeometry.size()) {
    _resizedAt = std::chrono::steady_clock::now();
    followSize();
    if (!_askedSize.isEmpty() && !newGeometry.isEmpty())
      _covered = coverage();
    update();
  }
}

// How much of the view a picture as big as was last asked for covers, each way.
QSizeF PhSceneView::coverage() const {
  const QSizeF whole = _askedSize * scaleBetween(_askedSize, size());
  return {whole.width() / width(), whole.height() / height()};
}

void PhSceneView::followSize() {
  const QSizeF now = size();
  if (now == _askedSize) {
    _sizeTimer->stop();
    return;
  }
  const auto time = std::chrono::steady_clock::now();
  const auto lookAgainAt = [&](std::chrono::steady_clock::time_point then) {
    _sizeTimer->start(std::chrono::ceil<std::chrono::milliseconds>(
        std::max(then - time, std::chrono::steady_clock::duration::zero())));
  };
  QSizeF asked = now;
  if (_renderingActive && _runtime && !_sceneId.empty() && hasGpuDevice() &&
      !_askedSize.isEmpty() && !now.isEmpty()) {
    // showPicture() looks again when it comes.
    if (!_askedTook && time < _askedAt + kPictureWait)
      return lookAgainAt(_askedAt + kPictureWait);
    const auto restsAt = _resizedAt + kResizeRest;
    if (time < restsAt) {
      const QSizeF covered = coverage();
      const QSizeF room = roomToGrow();
      const auto isShort = [](qreal covers, qreal before, qreal spare) {
        return covers < 0.998 ||
               (spare > 1.0 && covers < 1.1 && covers < before);
      };
      if (!isShort(covered.width(), _covered.width(), room.width()) &&
          !isShort(covered.height(), _covered.height(), room.height()) &&
          scaleBetween(_askedSize, now) < 1.25)
        return lookAgainAt(restsAt);
      // No more than half of the GPU's time.
      if (_askedTook && time < _askedAt + *_askedTook * 2)
        return lookAgainAt(std::min(_askedAt + *_askedTook * 2, restsAt));
      asked = {std::ceil(now.width() * room.width()),
               std::ceil(now.height() * room.height())};
    }
  }
  _sizeTimer->stop();
  _isHurried = asked != now && (_isHurried || _askedTook > kSlowPicture);
  _askedSize = asked;
  _askedAt = time;
  _askedTook.reset();
  onViewportResized(static_cast<uint32_t>(asked.width()),
                    static_cast<uint32_t>(asked.height()));
}

// The same view, on a screen of another scale or in a window on one.
void PhSceneView::itemChange(ItemChange change, const ItemChangeData &value) {
  QQuickItem::itemChange(change, value);
  if (change == ItemDevicePixelRatioHasChanged ||
      (change == ItemSceneChange && value.window)) {
    refreshRenderRequest();
    update();
  }
}

qreal PhSceneView::pixelRatio() const {
  return window() ? window()->effectiveDevicePixelRatio() : 1.0;
}

void PhSceneView::askForScreenPixels(PhSceneRenderRequest &request) const {
  const QSize pixels = (_askedSize * pixelRatio()).toSize();
  request.width = pixels.width();
  request.height = pixels.height();
  request.pixelRatio = static_cast<float>(pixelRatio());
  request.enabled = !pixels.isEmpty();
}

QRectF PhSceneView::pictureRect() const {
  const qreal ratio = pixelRatio();
  return {QPointF(0, 0), QSizeF((size() * ratio).toSize()) / ratio};
}

qreal PhSceneView::fittedScale(const QSizeF &all, const QSizeF &from,
                               const QSizeF &to) {
  if (all.isEmpty())
    return 1.0;
  const auto scale = [&](const QSizeF &view) {
    return std::min(view.width() / all.width(), view.height() / all.height());
  };
  return scale(to) / scale(from);
}

PhSceneView::Place PhSceneView::placeOf(const QSize &pixels) const {
  const qreal ratio = pixelRatio();
  if (pixels == (size() * ratio).toSize())
    return {pictureRect(), QRectF(QPointF(0, 0), pixels)};
  const QSizeF from = QSizeF(pixels) / ratio;
  const qreal scale = scaleBetween(from, size());
  QRectF whole(QPointF(0, 0), from * scale);
  whole.moveCenter(boundingRect().center());
  // Nothing clips the node to the view.
  const QRectF seen = whole & boundingRect();
  const qreal finer = ratio / scale;
  return {seen, QRectF((seen.topLeft() - whole.topLeft()) * finer,
                       seen.size() * finer)};
}

void PhSceneView::showPicture(PhSceneFrameNode &node) {
  node.sync(latestRuntimeFrame(), pictureRect(), _surface);
  const QSize shown = node.shownSize();
  if (shown.isEmpty())
    return;
  const Place place = placeOf(shown);
  node.place(place.rect, place.part);
  if (!_askedTook && shown == (_askedSize * pixelRatio()).toSize()) {
    _askedTook = std::chrono::steady_clock::now() - _askedAt;
    if (size() != _askedSize)
      QMetaObject::invokeMethod(this, &PhSceneView::followSize,
                                Qt::QueuedConnection);
  }
}

void PhSceneView::setSelectionModel(PhSelectionModel *selection) {
  if (_selection == selection)
    return;
  if (_selection)
    disconnect(_selection, nullptr, this, nullptr);
  _selection = selection;
  if (_selection)
    connect(_selection, &PhSelectionModel::changed, this,
            [this](const PhSelectionModel::Selection &current) {
              reflectSelection(current);
            });
}

bool PhSceneView::canDropItem(const QString &descriptor) const {
  const auto target = hasScene() ? dropTarget() : std::nullopt;
  return target && PhDragItem::canDropAny(descriptor, *target);
}

void PhSceneView::moveDropPreview(qreal viewportX, qreal viewportY) {
  if (!hasDropPreview())
    return;
  _dropPreviewPos = QPointF(viewportX, viewportY);
  // The drag moves far faster than the scene steps: keep the newest position
  // and send it when the one in flight has landed.
  if (_dropPreviewMoveInFlight) {
    _dropPreviewMovePending = true;
    return;
  }
  _dropPreviewMoveInFlight = true;
  _dropPreviewMovePending = false;
  sendDropPreviewMove();
}

void PhSceneView::dropPreviewMoveLanded() {
  _dropPreviewMoveInFlight = false;
  if (_dropPreviewMovePending && hasDropPreview()) {
    _dropPreviewMoveInFlight = true;
    _dropPreviewMovePending = false;
    sendDropPreviewMove();
  }
  update();
}

void PhSceneView::deleteSelection() {
  PhSelectionEdits edits(_selection);
  edits.remove(baseSceneId(), edits.selectedIn(baseSceneId()));
}

void PhSceneView::duplicateSelection() {
  PhSelectionEdits edits(_selection);
  edits.duplicate(baseSceneId(), edits.selectedIn(baseSceneId()));
}

void PhSceneView::copySelection() {
  PhSelectionEdits edits(_selection);
  edits.copy(baseSceneId(), edits.selectedIn(baseSceneId()));
}

void PhSceneView::cutSelection() {
  PhSelectionEdits edits(_selection);
  edits.cut(baseSceneId(), edits.selectedIn(baseSceneId()));
}

void PhSceneView::pasteBesideSelection() {
  PhSelectionEdits(_selection).pasteBesideSelection(baseSceneId());
}

void PhSceneView::selectAll() {
  PhSelectionEdits(_selection).selectAll(baseSceneId());
}

void PhSceneView::armMarquee(const QPointF &origin) {
  if (!_leftDown)
    return;
  _marqueeArmed = true;
  _marqueeOrigin = origin;
}

namespace {

PhInputServer *inputServer() {
  return PhEditor::engine().findSubsystem<PhInputServer>();
}

} // namespace

void PhSceneView::setBackgroundColor(const QColor &color) {
  if (_backgroundColor == color)
    return;
  _backgroundColor = color;
  emit backgroundColorChanged();
  refreshRenderRequest();
}

PhColor PhSceneView::clearColor() const {
  return PhColor(static_cast<float>(_backgroundColor.redF()),
                 static_cast<float>(_backgroundColor.greenF()),
                 static_cast<float>(_backgroundColor.blueF()), 1.0f);
}

void PhSceneView::setInputCaptured(bool captured) {
  if (_inputCaptured == captured)
    return;
  _inputCaptured = captured;
  _capturedPointer.reset();
  if (captured) {
    forceActiveFocus();
  } else if (auto *server = inputServer()) {
    // What was held in the view is let go there: its releases will not come
    // here any more.
    server->releaseKeys(PhInputScope::View);
    server->releasePointer(PhInputScope::View);
  }
  emit inputCapturedChanged();
}

void PhSceneView::submitCapturedPointer(PhPointerRecord::Kind kind,
                                        Qt::MouseButton button,
                                        const QPointF &position, float dx,
                                        float dy) {
  auto *server = inputServer();
  if (!server)
    return;
  PhPointerRecord record;
  record.kind = kind;
  record.button = PhInputTranslator::toPhMouseButton(button);
  record.hasPosition = true;
  record.x = static_cast<float>(position.x());
  record.y = static_cast<float>(position.y());
  record.dx = dx;
  record.dy = dy;
  if (kind == PhPointerRecord::Kind::Move && _capturedPointer) {
    record.dx = static_cast<float>(position.x() - _capturedPointer->x());
    record.dy = static_cast<float>(position.y() - _capturedPointer->y());
  }
  if (kind != PhPointerRecord::Kind::Wheel)
    _capturedPointer = position;
  server->submitPointer(PhInputScope::View, record, _sceneId);
}

void PhSceneView::keyPressEvent(QKeyEvent *e) {
  if (!_inputCaptured) {
    e->ignore();
    return;
  }
  e->accept();
  if (e->key() == Qt::Key_Escape && (e->modifiers() & Qt::ShiftModifier)) {
    setInputCaptured(false);
    return;
  }
  const PhKey key = PhInputTranslator::toPhKey(e);
  if (auto *server = inputServer(); server && key != PhKey::None)
    server->submitKey(PhInputScope::View, key,
                      e->isAutoRepeat() ? PhKeyRecord::Action::Repeat
                                        : PhKeyRecord::Action::Press);
}

void PhSceneView::keyReleaseEvent(QKeyEvent *e) {
  if (!_inputCaptured) {
    e->ignore();
    return;
  }
  e->accept();
  if (e->isAutoRepeat())
    return;
  const PhKey key = PhInputTranslator::toPhKey(e);
  if (auto *server = inputServer(); server && key != PhKey::None)
    server->submitKey(PhInputScope::View, key, PhKeyRecord::Action::Release);
}

void PhSceneView::focusOutEvent(QFocusEvent *e) {
  // Focus somewhere else is the input somewhere else.
  setInputCaptured(false);
  QQuickItem::focusOutEvent(e);
}

void PhSceneView::mousePressEvent(QMouseEvent *e) {
  if (_inputCaptured) {
    submitCapturedPointer(PhPointerRecord::Kind::Press, e->button(),
                          e->position());
    grabMouse();
    e->accept();
    return;
  }
  if (e->button() == Qt::LeftButton) {
    _leftDown = true;
    _marqueeArmed = false;
  }
  if (e->button() == Qt::RightButton)
    _rightPressPos = e->position();
  flushPendingPointerMove();
  const auto event = PhInputTranslator::toPhMouseButtonEvent(
      e, PhMouseButtonEvent::Action::Press);
  postViewportEvent(event, [this, event](bool consumed) {
    onAfterMousePress(event, consumed);
  });
  grabMouse();
  setKeepMouseGrab(true);
  // Take focus so viewport shortcuts reach the panel: this item does not handle
  // key events itself, so they propagate up to the QML Keys handler.
  forceActiveFocus();
  e->accept();
  // No update() here or in the other input handlers: input changes the scene,
  // the scene publishes a frame, and that frame is what redraws the view
  // (pollRuntimeFrame). Redrawing per event re-composited the whole editor
  // window for every pointer move -- over 100 times a second -- with nothing
  // new to show.
}

void PhSceneView::mouseMoveEvent(QMouseEvent *e) {
  if (_inputCaptured) {
    submitCapturedPointer(PhPointerRecord::Kind::Move, Qt::NoButton,
                          e->position());
    e->accept();
    return;
  }
  if (_marqueeArmed) {
    // A press that wobbles is still a click.
    const QPointF travel = e->position() - _marqueeOrigin;
    if (!_marqueeRect.isNull() ||
        qAbs(travel.x()) + qAbs(travel.y()) > kClickTravel) {
      _marqueeRect = QRectF(_marqueeOrigin, e->position()).normalized();
      emit marqueeRectChanged();
    }
  }
  postPointerMove(static_cast<float>(e->position().x()),
                  static_cast<float>(e->position().y()),
                  PhInputTranslator::toPhModifiers(e->modifiers()),
                  PointerMoveKind::Drag);
  e->accept();
}

void PhSceneView::mouseReleaseEvent(QMouseEvent *e) {
  if (_inputCaptured) {
    submitCapturedPointer(PhPointerRecord::Kind::Release, e->button(),
                          e->position());
    if (e->buttons() == Qt::NoButton)
      ungrabMouse();
    e->accept();
    return;
  }
  if (e->button() == Qt::LeftButton) {
    _leftDown = false;
    _marqueeArmed = false;
    if (!_marqueeRect.isNull()) {
      const QRectF rect = _marqueeRect;
      _marqueeRect = {};
      emit marqueeRectChanged();
      onMarqueeFinished(rect, PhInputTranslator::toPhModifiers(e->modifiers()));
    }
  }
  flushPendingPointerMove();
  const auto event = PhInputTranslator::toPhMouseButtonEvent(
      e, PhMouseButtonEvent::Action::Release);
  postViewportEvent(event, [this, event](bool) { onAfterMouseRelease(event); });
  if (e->buttons() == Qt::NoButton) {
    setKeepMouseGrab(false);
    ungrabMouse();
  }
  e->accept();
  // A right click, not a right drag, opens the menu -- after the grab is let
  // go, so the menu takes the pointer.
  if (e->button() == Qt::RightButton && _rightPressPos) {
    const QPointF travel = e->position() - *std::exchange(_rightPressPos, {});
    if (qAbs(travel.x()) + qAbs(travel.y()) <= kClickTravel && hasScene() &&
        presetKind())
      pickForContextMenu(e->position());
  }
}

void PhSceneView::showContextMenu(const QPointF &at,
                                  const ContextTarget &target) {
  const auto kind = hasScene() ? presetKind() : std::nullopt;
  if (!kind)
    return;
  const std::string sceneId = baseSceneId();
  const auto selectionKind = PhSelectionModel::Kind::Node;

  // What was clicked is what the menu is about: selected, unless it is one of
  // the selection already, which then stays whole (as in the outliner).
  PhSelectionEdits edits(_selection);
  if (_selection && !target.id.empty()) {
    const auto selected = edits.selectedIn(sceneId);
    if (std::ranges::find(selected, target.id) == selected.end())
      _selection->pick(selectionKind, sceneId, std::span(&target.id, 1),
                       PhSelectOp::Replace);
  }
  const bool hasSelection = !edits.selectedIn(sceneId).empty();

  // Popped up rather than exec'd, so no nested event loop runs under the
  // mouse handler; an action runs later, with the view perhaps gone.
  auto *menu = new QMenu();
  menu->setAttribute(Qt::WA_DeleteOnClose);
  QPointer<PhSceneView> view(this);

  phFillAddObjectMenu(menu->addMenu(tr("Add Object")), *kind,
                      [view, at](const QString &presetId) {
                        if (view)
                          view->addObjectAt(presetId, at, {});
                      });
  if (!target.id.empty())
    phFillAddObjectMenu(
        menu->addMenu(
            tr("Add Child to \"%1\"").arg(QString::fromStdString(target.name))),
        *kind, [view, at, parentId = target.id](const QString &presetId) {
          if (view)
            view->addObjectAt(presetId, at, parentId);
        });

  // The edits the view's keys make (ViewportEditKeys), with their keys.
  menu->addSeparator();
  auto edit = [&](const QString &label, bool enabled,
                  void (PhSceneView::*run)()) {
    QAction *action = menu->addAction(label, menu, [view, run] {
      if (view)
        (view->*run)();
    });
    action->setEnabled(enabled);
  };
  edit(tr("Cut\tCtrl+X"), hasSelection, &PhSceneView::cutSelection);
  edit(tr("Copy\tCtrl+C"), hasSelection, &PhSceneView::copySelection);
  edit(tr("Paste\tCtrl+V"), edits.canPaste(sceneId),
       &PhSceneView::pasteBesideSelection);
  edit(tr("Duplicate\tCtrl+D"), hasSelection, &PhSceneView::duplicateSelection);
  menu->addSeparator();
  edit(tr("Delete\tDel"), hasSelection, &PhSceneView::deleteSelection);
  menu->addSeparator();
  edit(tr("Select All\tCtrl+A"), true, &PhSceneView::selectAll);
  menu->popup(QCursor::pos());
}

void PhSceneView::hoverLeaveEvent(QHoverEvent *) {
  resetPointerMoveCoalescing();
  onHoverLeft();
}

void PhSceneView::hoverMoveEvent(QHoverEvent *e) {
  if (_inputCaptured) {
    submitCapturedPointer(PhPointerRecord::Kind::Move, Qt::NoButton,
                          e->position());
    return;
  }
  postPointerMove(static_cast<float>(e->position().x()),
                  static_cast<float>(e->position().y()),
                  PhInputTranslator::toPhModifiers(e->modifiers()),
                  PointerMoveKind::Hover);
}

void PhSceneView::resetPointerMoveCoalescing() {
  _pointerMovePending = false;
  _hasPointerMovePosted = false;
}

// Send a coalesced move now instead of waiting for the round trip in flight.
// Press/release/wheel must not overtake it in the mailbox: a release that
// lands before the last move of a drag would drop that move, leaving the
// object short of where the gesture ended.
void PhSceneView::flushPendingPointerMove() {
  if (!_pointerMovePending)
    return;
  _pointerMovePending = false;

  const float x = static_cast<float>(_pointerMovePendingPos.x());
  const float y = static_cast<float>(_pointerMovePendingPos.y());
  const PointerMoveKind kind = _pointerMovePendingKind;
  _hasPointerMovePosted = true;
  _pointerMovePostedPos = _pointerMovePendingPos;
  _pointerMovePostedKind = kind;
  postViewportEvent(PhMouseMoveEvent{.x = x,
                                     .y = y,
                                     .dx = 0.0f,
                                     .dy = 0.0f,
                                     .modifiers = _pointerMovePendingModifiers},
                    [this, x, y, kind](bool) {
                      if (kind == PointerMoveKind::Hover)
                        onHoverMoved(x, y);
                      else
                        onAfterMouseMove();
                    });
}

void PhSceneView::postPointerMove(float x, float y, uint32_t modifiers,
                                  PointerMoveKind kind) {
  const QPointF pos(x, y);

  // A move that does not move the cursor cannot change anything downstream.
  if (_hasPointerMovePosted && kind == _pointerMovePostedKind &&
      pos == _pointerMovePostedPos)
    return;

  // Fold into the pending slot while a round trip is outstanding: only the
  // newest position matters, and it is posted when the in-flight one returns.
  // Drags carry absolute positions (dx/dy are always 0 here) and the scene
  // derives its own deltas, so dropping intermediate points changes where the
  // gesture passes through, never where it ends up.
  if (_pointerMoveInFlight) {
    _pointerMovePending = true;
    _pointerMovePendingPos = pos;
    _pointerMovePendingModifiers = modifiers;
    _pointerMovePendingKind = kind;
    return;
  }

  _pointerMoveInFlight = true;
  _hasPointerMovePosted = true;
  _pointerMovePostedPos = pos;
  _pointerMovePostedKind = kind;
  postViewportEvent(
      PhMouseMoveEvent{
          .x = x, .y = y, .dx = 0.0f, .dy = 0.0f, .modifiers = modifiers},
      [this, x, y, kind](bool) {
        _pointerMoveInFlight = false;
        if (kind == PointerMoveKind::Hover)
          onHoverMoved(x, y);
        else
          onAfterMouseMove();
        if (!_pointerMovePending)
          return;
        _pointerMovePending = false;
        postPointerMove(static_cast<float>(_pointerMovePendingPos.x()),
                        static_cast<float>(_pointerMovePendingPos.y()),
                        _pointerMovePendingModifiers, _pointerMovePendingKind);
      });
}

void PhSceneView::wheelEvent(QWheelEvent *e) {
  if (_inputCaptured) {
    // In notches, as everywhere else wheels are counted.
    submitCapturedPointer(PhPointerRecord::Kind::Wheel, Qt::NoButton,
                          e->position(),
                          static_cast<float>(e->angleDelta().x()) / 120.0f,
                          static_cast<float>(e->angleDelta().y()) / 120.0f);
    e->accept();
    return;
  }
  flushPendingPointerMove();
  if (hasScene()) {
    postViewportEvent(PhInputTranslator::toPhMouseScrollEvent(e),
                      [this](bool) { onAfterWheelScroll(); });
    e->accept();
  }
}

void PhSceneView::pinchZoom(float scaleDelta) {
  if (!hasScene())
    return;

  PhMouseScrollEvent scroll;
  scroll.gesture = PhMouseScrollEvent::Gesture::Zoom;
  scroll.dy = scaleDelta;
  flushPendingPointerMove();
  postViewportEvent(scroll, [this](bool) { onAfterWheelScroll(); });
}

void PhSceneView::beginNavDrag(NavTool tool) {
  if (!hasScene())
    return;
  if (_navDragging)
    endNavDrag();
  _navDragging = true;
  _navTool = tool;
  // For the whole application, not for this item: the cursor an item sets
  // shows only while the pointer is over it, and the drag wanders off the
  // view onto its neighbours.
  QGuiApplication::setOverrideCursor(
      QCursor(tool == Pan ? Qt::ClosedHandCursor : Qt::SizeVerCursor));
  onNavDragBegin();
}

void PhSceneView::navDrag(qreal dxPixels, qreal dyPixels) {
  if (_navDragging)
    onNavDrag(_navTool, static_cast<float>(dxPixels),
              static_cast<float>(dyPixels));
}

void PhSceneView::endNavDrag() {
  if (!_navDragging)
    return;
  _navDragging = false;
  QGuiApplication::restoreOverrideCursor();
  onNavDragEnd();
}

bool PhSceneView::event(QEvent *e) {
  // Taken, a key is the scene's: the editor's shortcuts (Delete, Ctrl+D, the
  // menu's) must not act on it first.
  if (e->type() == QEvent::ShortcutOverride && _inputCaptured) {
    e->accept();
    return true;
  }
  if (e->type() == QEvent::NativeGesture) {
    auto *g = static_cast<QNativeGestureEvent *>(e);
    const Qt::NativeGestureType type = g->gestureType();

    // Accept the begin/end bookends so the delivery agent keeps routing the
    // zoom updates in between to this item.
    if (type == Qt::BeginNativeGesture || type == Qt::EndNativeGesture) {
      e->accept();
      return true;
    }

    if (type == Qt::ZoomNativeGesture && hasScene()) {
      // value() is a signed incremental scale factor (>0 zoom in).
      pinchZoom(static_cast<float>(g->value()));
      e->accept();
      return true;
    }
  }
  return QQuickItem::event(e);
}

void PhSceneView::invalidateSceneGraph() {
  doInvalidateSceneGraph();
  // The device goes with the scene graph (the view moved to another window, a
  // dock was floated). The next one is asked for when the view is next drawn,
  // and may well be one that shares where this one did not.
  _surfaceDevice.reset();
  _surface.reset();
  _sharingUnavailable = false;
}
// Leaving a window is leaving its device as well: under Vulkan each window
// draws with one of its own.
void PhSceneView::releaseResources() { invalidateSceneGraph(); }
