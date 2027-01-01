#pragma once

#include "common/PhEditorApi.hpp"
#include "common/PhSelectionModel.hpp"
#include "viewport/PhSharedFrameSurface.hpp"
#include <input/PhInputServer.hpp>
#include <os/PhCursor.hpp>
#include <scene/PhDropServer.hpp>
#include <scene/PhObjectPreset.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <QColor>
#include <QPointF>
#include <QQuickItem>
#include <QRectF>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>

class PhSceneFrameNode;
class QTimer;

class PH_EDITOR_API PhSceneView : public QQuickItem {
  Q_OBJECT
  // Of the scene it shows; empty for none.
  Q_PROPERTY(QString sceneId READ sceneId NOTIFY sceneIdChanged)
  Q_PROPERTY(float sceneFps READ sceneFps NOTIFY sceneFpsChanged)
  // The selection rectangle being dragged out, in item coordinates; empty
  // while there is none.
  Q_PROPERTY(QRectF marqueeRect READ marqueeRect NOTIFY marqueeRectChanged)
  // The scene has the keyboard and mouse: they go to its input (View scope,
  // what a Keyboard or Mouse node set to View hears) instead of to the
  // editing tools and shortcuts. Shift+Esc, or focus going elsewhere, gives
  // them back.
  Q_PROPERTY(bool inputCaptured READ inputCaptured WRITE setInputCaptured NOTIFY
                 inputCapturedChanged)
  // Where the scene draws nothing. The panel binds the theme's viewport
  // background, so the view matches the chrome around it.
  Q_PROPERTY(QColor backgroundColor READ backgroundColor WRITE
                 setBackgroundColor NOTIFY backgroundColorChanged)

public:
  explicit PhSceneView(QQuickItem *parent = nullptr);
  ~PhSceneView() override;

  virtual void clearScene();
  void setRuntime(std::shared_ptr<PhSceneRuntime> runtime);
  const std::string &baseSceneId() const { return _sceneId; }
  QString sceneId() const { return QString::fromStdString(_sceneId); }
  bool hasScene() const { return !_sceneId.empty(); }
  uint64_t viewportId() const { return _viewportId; }

  // QQuickWidget keeps native touchpad pinch events at the widget boundary.
  // The host forwards their incremental scale delta through this common entry
  // point so every scene viewport receives the same zoom gesture.
  void pinchZoom(float scaleDelta);

  // Scene update rate reported by the owning runtime (the runtime-thread loop
  // rate when threaded, or the engine tick rate when non-threaded).
  float sceneFps() const;
  QRectF marqueeRect() const { return _marqueeRect; }
  bool inputCaptured() const { return _inputCaptured; }
  void setInputCaptured(bool captured);
  QColor backgroundColor() const { return _backgroundColor; }
  void setBackgroundColor(const QColor &color);

  // Navigation by dragging from an overlay button, for pointers that have no
  // middle button or wheel to speak of (a remote desktop, a pen). The press
  // lands on the button, not on the view, so the button drives the drag:
  // begin on press, navDrag with the cursor's whole movement since the press,
  // end on release. The tool's cursor is shown everywhere until then.
  enum NavTool { Pan, Zoom };
  Q_ENUM(NavTool)
  Q_INVOKABLE void beginNavDrag(NavTool tool);
  Q_INVOKABLE void navDrag(qreal dxPixels, qreal dyPixels);
  Q_INVOKABLE void endNavDrag();

  // The shared selection: picks here are reported to it and the view shows it.
  void setSelectionModel(PhSelectionModel *selection);

  // Drag descriptors (PhDragItem) dropped on the view. canDropItem answers
  // whether any of it would make something in the scene shown, for the drop
  // zone's feedback; dropItem makes it at a viewport point (logical pixels),
  // where the kind of view decides what "at" means.
  Q_INVOKABLE virtual bool canDropItem(const QString &descriptor) const;
  Q_INVOKABLE virtual void dropItem(const QString &descriptor, qreal viewportX,
                                    qreal viewportY) {}

  // What a drop would make, shown in the scene while the drag is over the
  // view (Unity's drag preview): begin makes it, move puts it where the
  // cursor points, end takes it away. It is editor-only -- not drawn to the
  // outputs, not in the outliner, not saved -- and a drop while it is up
  // keeps it, as the real thing, where it was shown. A kind of view that has
  // none leaves these as they are.
  Q_INVOKABLE virtual void beginDropPreview(const QString &descriptor,
                                            qreal viewportX, qreal viewportY) {}
  Q_INVOKABLE void moveDropPreview(qreal viewportX, qreal viewportY);
  Q_INVOKABLE virtual void endDropPreview() {}

  // Edits on the selection from the view's keys (PhSelectionEdits). They act
  // only on a selection of this view's scene; paste goes beside the active
  // object, or to the top level when there is none.
  Q_INVOKABLE void deleteSelection();
  Q_INVOKABLE void duplicateSelection();
  Q_INVOKABLE void copySelection();
  Q_INVOKABLE void cutSelection();
  Q_INVOKABLE void pasteBesideSelection();
  Q_INVOKABLE void selectAll();

signals:
  void sceneIdChanged();
  void sceneFpsChanged();
  void marqueeRectChanged();
  void inputCapturedChanged();
  void backgroundColorChanged();

protected:
  bool isTextureProvider() const override { return true; }
  QSGNode *updatePaintNode(QSGNode *oldNode,
                           UpdatePaintNodeData *) override final;
  void geometryChange(const QRectF &newGeometry,
                      const QRectF &oldGeometry) override;
  void itemChange(ItemChange change, const ItemChangeData &value) override;
  void mousePressEvent(QMouseEvent *e) override;
  void mouseMoveEvent(QMouseEvent *e) override;
  void mouseReleaseEvent(QMouseEvent *e) override;
  void hoverMoveEvent(QHoverEvent *e) override;
  void hoverLeaveEvent(QHoverEvent *e) override;
  void wheelEvent(QWheelEvent *e) override;
  void keyPressEvent(QKeyEvent *e) override;
  void keyReleaseEvent(QKeyEvent *e) override;
  void focusOutEvent(QFocusEvent *e) override;
  // Catches touchpad pinch (QNativeGestureEvent / ZoomNativeGesture) and feeds
  // it to the scene as a zoom scroll event.
  bool event(QEvent *e) override;

  virtual void onViewportResized(uint32_t w, uint32_t h) = 0;
  virtual void onHoverLeft() {}
  virtual void onHoverMoved(float x, float y) {}
  // What a move of the pointer may change in the picture without the scene
  // taking it, as a number: a handle that lights up under it. Asked on the
  // scene's thread, before and after; while it stays the same, a scene that
  // stands still is not drawn again. None: any move may change anything.
  virtual std::function<size_t()> pointerFeedback() const { return {}; }
  virtual void onAfterMousePress(const PhMouseButtonEvent &event,
                                 bool consumed) {}
  virtual void onAfterMouseMove() {}
  virtual void onAfterMouseRelease(const PhMouseButtonEvent &event) {}
  virtual void onAfterWheelScroll() {}
  // A left press the scene did not take may start a marquee: a view calls this
  // from onAfterMousePress (which lands after the press, so it says nothing if
  // the button is up by then). Dragged past a few pixels the rectangle shows;
  // the release hands it to onMarqueeFinished, before onAfterMouseRelease.
  void armMarquee(const QPointF &origin);
  // How far (|dx| + |dy|, logical pixels) a press may travel and still be a
  // click rather than a drag.
  static constexpr qreal kClickTravel = 4.0;
  bool isLeftButtonDown() const { return _leftDown; }
  virtual void onMarqueeFinished(const QRectF &rect, uint32_t modifiers) {}
  // The right-click menu. A right click that does not travel asks the view
  // what is under it (pickForContextMenu), and the menu then acts on that:
  // it is selected unless already part of the selection, so the edits (cut,
  // copy, paste, duplicate, delete) take what was clicked, and "Add Child"
  // puts something under it. Off everything, the edits take the selection.
  //
  // presetKind says what can be made in this view's scene
  // (PhObjectPresetRegistry), and addObjectAt makes it where the click was
  // (logical pixels): an empty preset id is an empty node, an empty parent id
  // is the view's usual place for new things (as a drop puts them). A view
  // with nothing to offer answers no kind, and has no menu.
  struct ContextTarget {
    std::string id; // empty: the click was on nothing
    std::string name;
  };
  virtual std::optional<PhSceneKind> presetKind() const { return std::nullopt; }
  virtual void addObjectAt(const QString &presetId, const QPointF &at,
                           const std::string &parentId) {}
  // Finds what is under `at` on the scene thread and hands it to
  // showContextMenu back on this one. The default finds nothing.
  virtual void pickForContextMenu(const QPointF &at) {
    showContextMenu(at, {});
  }
  void showContextMenu(const QPointF &at, const ContextTarget &target);
  // The three halves of a navigation drag. Begin snapshots the view; each
  // drag call is measured from that snapshot, never from the previous call.
  virtual void onNavDragBegin() {}
  virtual void onNavDrag(NavTool tool, float dx, float dy) {}
  virtual void onNavDragEnd() {}
  virtual void onPreRender() {}
  // Where a drop on this view goes (PhDropServer), while it shows a scene.
  virtual std::optional<PhDropTarget> dropTarget() const {
    return std::nullopt;
  }

  // The drop preview's bookkeeping, the same for every kind of view: the
  // editor-only node holding it (empty: none up), the drag it was made for,
  // and the newest cursor position. Moves are coalesced to one scene task in
  // flight, as pointer moves are: a view sends the newest position in
  // sendDropPreviewMove and calls dropPreviewMoveLanded once its task has
  // run, which sends what arrived meanwhile. A view whose preview is not a
  // node of its own says it is up through hasDropPreview.
  virtual void sendDropPreviewMove() {}
  virtual bool hasDropPreview() const { return !_dropPreviewId.empty(); }
  void dropPreviewMoveLanded();
  std::string _dropPreviewId;
  QString _dropPreviewDescriptor;
  QPointF _dropPreviewPos;
  bool _dropPreviewMoveInFlight = false;
  bool _dropPreviewMovePending = false;
  virtual void doRender() = 0;
  virtual QSGNode *doUpdatePaintNode(QSGNode *oldNode) = 0;
  virtual void doInvalidateSceneGraph() = 0;

  static bool hasGpuDevice();

  // Maps an engine cursor intent to the equivalent Qt cursor.
  static Qt::CursorShape toQtCursor(PhCursorShape shape);

  void postSceneTask(std::function<void(PhScene &)> task);
  // One that says whether it changed anything, and the scene is drawn again
  // for it only then (PhSceneRuntime::postLook); and one that only reads.
  void postSceneLook(std::function<bool(PhScene &)> look);
  void askScene(std::function<void(PhScene &)> question);
  bool runSceneTask(std::function<void(PhScene &)> task);
  // `afterPublish` runs on the GUI thread once the task's step has published
  // the object directory, so the panels that read it see what the task made.
  bool runSceneTask(std::function<void(PhScene &)> task,
                    std::function<void()> afterPublish);
  void setSceneId(std::string sceneId);
  void setRuntimeRenderRequest(PhSceneRenderRequest request);
  // The screen's pixels to one of the view's, by which the item is measured:
  // more than one where the screen is enlarged.
  qreal pixelRatio() const;
  // As many pixels as the view has on the screen, for `request`'s picture...
  void askForScreenPixels(PhSceneRenderRequest &request) const;
  // ...and where in the view that picture lies pixel on pixel.
  QRectF pictureRect() const;
  // Shows the runtime's latest picture through `node`. One of the view as big
  // as it was before is never stretched: it lies where the next will have what
  // is in it.
  void showPicture(PhSceneFrameNode &node);
  // Where one of `pixels` lies, and which part of it is seen, in its pixels.
  struct Place {
    QRectF rect;
    QRectF part;
  };
  Place placeOf(const QSize &pixels) const;
  // How much larger what is in the picture is once the view is `to` big and
  // no longer `from`. By its height, as a lens goes; the middle stays there.
  virtual qreal scaleBetween(const QSizeF &from, const QSizeF &to) const {
    return to.height() / from.height();
  }
  // Whether the picture asked for is only one on the way to another size, of a
  // scene that takes long to draw.
  bool isHurried() const { return _isHurried; }
  // How many times as big as the view its pictures are while it is being
  // resized, for the next sizes to be a part of them.
  virtual QSizeF roomToGrow() const { return {1.0, 1.0}; }
  // Of a view that always just holds `all`.
  static qreal fittedScale(const QSizeF &all, const QSizeF &from,
                           const QSizeF &to);
  PhColor clearColor() const;
  std::shared_ptr<const PhSceneRenderFrame> latestRuntimeFrame() const;
  // The textures this view currently offers the runtime to draw into, null
  // when it offers none. What PhSceneFrameNode::sync is handed alongside the
  // frame.
  const std::shared_ptr<PhSharedFrameSurface> &sharedSurface() const {
    return _surface;
  }
  virtual void onRuntimeChanged() {}
  // The shared selection changed; show it.
  virtual void reflectSelection(const PhSelectionModel::Selection &) {}
  // Published scene state, observed on the GUI thread even without new frames.
  virtual void onObjectDirectoryChanged(const PhSceneObjectDirectory &) {}
  // Re-send the current render request; called when rendering resumes so a
  // viewport that was paused (hidden) starts producing frames again.
  virtual void refreshRenderRequest() {}

private slots:
  void handleWindowChanged(QQuickWindow *window);
  void handleBeforeRendering();
  void handleBeforeSynchronizing();
  void invalidateSceneGraph();

private:
  // While the input is captured: what the pointer did, in this view's
  // pixels, for the scene's input.
  void submitCapturedPointer(PhPointerRecord::Kind kind, Qt::MouseButton button,
                             const QPointF &position, float dx = 0.0f,
                             float dy = 0.0f);
  bool _inputCaptured = false;
  std::optional<QPointF> _capturedPointer;
  QColor _backgroundColor = QColor(0x2a, 0x2a, 0x2d);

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
  // Pauses/resumes the runtime render request based on whether Qt is still
  // presenting this view (asked to draw but did not => hidden => stop rendering
  // it), and refreshes the sceneFps binding. Runs on the GUI thread (timer).
  void sampleVisibility();
  // Asks Qt to draw this view when the runtime has published a frame it has not
  // shown yet. GUI thread (timer).
  void pollRuntimeFrame();
  // Schedules a Qt render and remembers that one is owed, for hidden-view
  // detection.
  void requestRender();
  // Has the scene drawn as big as the view now is. While it is being resized
  // the last picture does, as long as it covers the view: then larger ones are
  // asked for, each once the one before is on screen.
  void followSize();
  QSizeF coverage() const;
  // Gate the runtime render request on whether the view is actually displayed.
  void setRenderingActive(bool active);
  // The textures to offer the runtime for a picture of `pixelSize`, made anew
  // when the size has changed. Null when there are none to offer.
  std::shared_ptr<PhGpuSharedSwapchain>
  sharedTargetsFor(const QSize &pixelSize);

protected:
  PhSelectionModel *_selection = nullptr;

private:
  bool _leftDown = false;
  // Where the right button went down, while it is down.
  std::optional<QPointF> _rightPressPos;
  bool _marqueeArmed = false;
  QPointF _marqueeOrigin;
  QRectF _marqueeRect;

  std::string _sceneId;
  std::shared_ptr<PhSceneRuntime> _runtime;
  std::shared_ptr<const PhSceneObjectDirectory> _objectDirectory;
  uint64_t _viewportId = 0;

  // What the view's textures are made on: the scene graph's device, taken the
  // first time the view is drawn and dropped when the scene graph goes. Set
  // on the render thread while the GUI thread is held, read on the GUI thread.
  std::shared_ptr<PhSharedFrameSurface::Device> _surfaceDevice;
  // The textures the runtime draws this view into, at the size last
  // requested. Null until the device is known, and for good once the engine
  // has said it cannot open them.
  std::shared_ptr<PhSharedFrameSurface> _surface;
  // The scene graph's renderer is not one that shares textures. Asked once
  // per scene graph.
  bool _sharingUnavailable = false;

  // How big the scene was last asked to draw the view, when, and how long that
  // took to get on screen (none: it has not yet). Larger than the view while
  // that is being resized.
  QSizeF _askedSize;
  std::chrono::steady_clock::time_point _askedAt{};
  std::optional<std::chrono::steady_clock::duration> _askedTook;
  bool _isHurried = false;
  // When it was last resized, and its coverage() then.
  std::chrono::steady_clock::time_point _resizedAt{};
  QSizeF _covered;
  QTimer *_sizeTimer = nullptr;

  // Whether the view is currently displayed; when false its runtime render
  // request is disabled so the scene thread skips rendering + readback for it.
  bool _renderingActive = true;
  // Incremented on the Qt render thread, drained on the GUI thread.
  std::atomic<uint32_t> _frameCount{0};
  // GUI-thread timer that samples visibility and refreshes QML bindings.
  QTimer *_fpsTimer = nullptr;
  // GUI-thread timer that watches for new runtime frames.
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
  // The navigation drag in progress, if any; GUI thread only.
  bool _navDragging = false;
  NavTool _navTool = Pan;
  PointerMoveKind _pointerMovePostedKind = PointerMoveKind::Hover;
  PointerMoveKind _pointerMovePendingKind = PointerMoveKind::Hover;
};
