#pragma once

#include <PhCursor.hpp>
#include <PhScene.hpp>
#include <PhSceneRuntime.hpp>
#include <QQuickItem>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <string>

class QTimer;

class PhSceneView : public QQuickItem {
  Q_OBJECT
  Q_PROPERTY(float renderFps READ renderFps NOTIFY renderFpsChanged)
  Q_PROPERTY(float sceneFps READ sceneFps NOTIFY sceneFpsChanged)

public:
  explicit PhSceneView(QQuickItem *parent = nullptr);
  ~PhSceneView() override;

  virtual void clearScene();
  void setRuntime(std::shared_ptr<PhSceneRuntime> runtime);
  const std::string &baseSceneId() const { return _sceneId; }
  bool hasScene() const { return !_sceneId.empty(); }
  uint64_t viewportId() const { return _viewportId; }

  // QQuickWidget keeps native touchpad pinch events at the widget boundary.
  // The host forwards their incremental scale delta through this common entry
  // point so every scene viewport receives the same zoom gesture.
  void pinchZoom(float scaleDelta);

  // Latest instantaneous viewport present rate (1 / interval between
  // handleBeforeRendering() calls), updated every frame without smoothing.
  float renderFps() const { return _renderFps.load(std::memory_order_relaxed); }

  // Scene update rate reported by the owning runtime (the runtime-thread loop
  // rate when threaded, or the engine tick rate when non-threaded).
  float sceneFps() const;

signals:
  void renderFpsChanged();
  void sceneFpsChanged();

protected:
  bool isTextureProvider() const override { return true; }
  QSGNode *updatePaintNode(QSGNode *oldNode,
                           UpdatePaintNodeData *) override final;
  void geometryChange(const QRectF &newGeometry,
                      const QRectF &oldGeometry) override;
  void mousePressEvent(QMouseEvent *e) override;
  void mouseMoveEvent(QMouseEvent *e) override;
  void mouseReleaseEvent(QMouseEvent *e) override;
  void hoverEnterEvent(QHoverEvent *e) override;
  void hoverMoveEvent(QHoverEvent *e) override;
  void hoverLeaveEvent(QHoverEvent *e) override;
  void wheelEvent(QWheelEvent *e) override;
  // Catches touchpad pinch (QNativeGestureEvent / ZoomNativeGesture) and feeds
  // it to the scene as a zoom scroll event.
  bool event(QEvent *e) override;

  virtual void onViewportResized(uint32_t w, uint32_t h) = 0;
  virtual void onHoverEntered() {}
  virtual void onHoverLeft() {}
  virtual void onHoverMoved(float x, float y) {}
  virtual void onAfterMousePress(const PhMouseButtonEvent &event,
                                 bool consumed) {}
  virtual void onAfterMouseMove() {}
  virtual void onAfterMouseRelease(const PhMouseButtonEvent &event) {}
  virtual void onAfterWheelScroll() {}
  virtual void onPreRender() {}
  virtual void doRender() = 0;
  virtual QSGNode *doUpdatePaintNode(QSGNode *oldNode) = 0;
  virtual void doInvalidateSceneGraph() = 0;

  static bool hasGpuDevice();

  // Maps an engine cursor intent to the equivalent Qt cursor.
  static Qt::CursorShape toQtCursor(PhCursorShape shape);

  void postSceneTask(std::function<void(PhScene &)> task);
  bool runSceneTask(std::function<void(PhScene &)> task);
  void setSceneId(std::string sceneId);
  void setRuntimeRenderRequest(PhSceneRenderRequest request);
  std::shared_ptr<const PhSceneRenderFrame> latestRuntimeFrame() const;
  virtual void onRuntimeChanged() {}
  // Re-send the current render request; called when rendering resumes so a
  // viewport that was paused (hidden) starts producing frames again.
  virtual void refreshRenderRequest() {}

private slots:
  void handleWindowChanged(QQuickWindow *window);
  void handleBeforeRendering();
  void handleBeforeSynchronizing();
  void invalidateSceneGraph();

private:
  void postViewportEvent(PhEvent event,
                         std::function<void(bool)> completion = {});
  // Hover and drag moves both arrive at the mouse poll rate, far above the
  // scene step rate. Posting each one floods the runtime mailbox, and every
  // task that runs marks the scene dirty, so the runtime re-renders and (while
  // dragging) re-applies a property edit for input the scene cannot consume
  // that fast anyway. Keep at most one round trip in flight and remember only
  // the newest position; the final position is still always delivered.
  enum class PointerMoveKind { Hover, Drag };
  void postPointerMove(float x, float y, uint32_t modifiers,
                       PointerMoveKind kind);
  void resetPointerMoveCoalescing();
  void flushPendingPointerMove();
  void releaseResources() override final;
  // Computes a time-windowed average from the frames counted since the last
  // sample, then emits renderFpsChanged(). Runs on the GUI thread (timer).
  // Also pauses/resumes the runtime render request based on whether Qt is still
  // presenting this view (asked to draw but did not => hidden => stop rendering
  // it).
  void sampleRenderFps();
  // Asks Qt to draw this view when the runtime has published a frame it has not
  // shown yet. GUI thread (timer).
  void pollRuntimeFrame();
  // Schedules a Qt render and remembers that one is owed, for hidden-view
  // detection.
  void requestRender();
  // Gate the runtime render request on whether the view is actually displayed.
  void setRenderingActive(bool active);

  std::string _sceneId;
  std::shared_ptr<PhSceneRuntime> _runtime;
  uint64_t _viewportId = 0;

  // Whether the view is currently displayed; when false its runtime render
  // request is disabled so the scene thread skips rendering + readback for it.
  bool _renderingActive = true;
  // Incremented on the Qt render thread, drained on the GUI thread.
  std::atomic<uint32_t> _frameCount{0};
  // Latest instantaneous present rate, written on the render thread.
  std::atomic<float> _renderFps{0.0f};
  // Render-thread timestamp of the previous frame, for the instantaneous rate.
  std::chrono::steady_clock::time_point _lastRenderTime{};
  // GUI-thread timer that samples the rate and refreshes QML bindings.
  QTimer *_fpsTimer = nullptr;
  // GUI-thread timer that watches for new runtime frames.
  QTimer *_frameTimer = nullptr;
  // The runtime frame a render was last requested for; GUI thread only.
  uint64_t _requestedFrameIndex = 0;
  // When the oldest render still owed was requested (epoch = none owed); GUI
  // thread only.
  std::chrono::steady_clock::time_point _renderOwedSince{};
  // Pointer-move coalescing state; GUI thread only (completions are marshaled
  // back to it), so no synchronization is needed.
  bool _pointerMoveInFlight = false;
  bool _pointerMovePending = false;
  bool _hasPointerMovePosted = false;
  QPointF _pointerMovePostedPos;
  QPointF _pointerMovePendingPos;
  uint32_t _pointerMovePendingModifiers = 0;
  PointerMoveKind _pointerMovePostedKind = PointerMoveKind::Hover;
  PointerMoveKind _pointerMovePendingKind = PointerMoveKind::Hover;
};
