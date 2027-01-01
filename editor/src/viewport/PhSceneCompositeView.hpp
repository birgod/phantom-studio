#pragma once

#include "common/PhSelectionModel.hpp"
#include "viewport/PhSceneFrameNode.hpp"
#include "viewport/PhSceneView.hpp"
#include <math/PhRect.hpp>
#include <math/PhVector.hpp>
#include <scene/composite/PhTextWriting.hpp>
#include <scene/composite/components/PhBoxToolLayerComponent.hpp>
#include <scene/composite/components/PhCanvasControllerLayerComponent.hpp>
#include <scene/composite/components/PhCropEditLayerComponent.hpp>
#include <scene/composite/components/PhGradientEditLayerComponent.hpp>
#include <scene/composite/components/PhPenLayerComponent.hpp>
#include <scene/composite/components/PhShapeEditLayerComponent.hpp>
#include <scene/composite/components/PhTransformGizmoLayerComponent.hpp>

#include <QColor>
#include <QPointF>
#include <QRectF>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>
#include <functional>
#include <string>
#include <vector>

class PhSceneComposite;

class PH_EDITOR_API PhSceneCompositeView : public PhSceneView {
  Q_OBJECT
  QML_NAMED_ELEMENT(PhSceneCompositeView)
  Q_PROPERTY(float viewZoom READ viewZoom NOTIFY viewChanged)
  Q_PROPERTY(QPointF viewOffset READ viewOffset NOTIFY viewChanged)
  // Select places the transform gizmo on the selected node; Edit swaps it for
  // the overlay that edits that node's shape (warp lattice, vector outline).
  // Which editor that is comes from the shape provider's PhMeta::EditComponent,
  // never from the tool -- a node carries at most one (PhComponentRules).
  // Crop swaps it for the crop tool, on a node whose picture can be cropped.
  // Its own mode rather than part of Edit: a warped picture has both. So is
  // Gradient, which has the handles of a shape's gradients.
  // Pen is on no node: it draws paths on the canvas, each a new Shape layer.
  // Nor are those from Rectangle on: they drag out a new Shape or Text layer,
  // and give way to Select once there is one.
  Q_PROPERTY(
      ToolMode toolMode READ toolMode WRITE setToolMode NOTIFY toolModeChanged)
  // False when the selected node has nothing to edit, so the UI can disable
  // the Edit affordance instead of switching to an empty overlay.
  Q_PROPERTY(bool selectionEditable READ selectionEditable NOTIFY
                 selectionEditableChanged)
  // The same for Crop: whether the selected node's source can be cropped.
  Q_PROPERTY(bool selectionCroppable READ selectionCroppable NOTIFY
                 selectionCroppableChanged)
  // And for Gradient: whether something of the selected node has one.
  Q_PROPERTY(bool selectionHasGradient READ selectionHasGradient NOTIFY
                 selectionHasGradientChanged)
  // Whether drags are pulled onto canvas/layer centres, canvas edges and
  // guide lines. One switch for the whole 2D editor: the scene holds it, every
  // drag reads it there, so Select and Edit cannot disagree about it.
  Q_PROPERTY(bool snapEnabled READ snapEnabled WRITE setSnapEnabled NOTIFY
                 snapEnabledChanged)
  // Whether what a Text layer says is being written: with writeText(), as it is
  // typed, until finishWriting(). A click with the Text tool begins it, and a
  // double-click on such a layer; a press on the view is done with it.
  Q_PROPERTY(bool writing READ isWriting NOTIFY writingChanged)
  // Where that layer is meanwhile, in the view.
  Q_PROPERTY(QRectF writingRect READ writingRect NOTIFY writingRectChanged)

public:
  enum ToolMode {
    Select,
    Edit,
    Crop,
    Pen,
    Gradient,
    Rectangle,
    Ellipse,
    Polygon,
    Star,
    Text
  };
  Q_ENUM(ToolMode)

  explicit PhSceneCompositeView(QQuickItem *parent = nullptr);
  ~PhSceneCompositeView() override;

  void setSceneId(std::string sceneId);
  void clearScene() override;

  float viewZoom() const;
  QPointF viewOffset() const;
  // Whether all of the canvases is kept in view (PhSceneComposite::fitView).
  bool isViewFitted() const { return _isViewFitted; }

  ToolMode toolMode() const { return _toolMode; }
  void setToolMode(ToolMode mode);
  bool selectionEditable() const { return _selectionEditable; }
  bool selectionCroppable() const { return _selectionCroppable; }
  bool selectionHasGradient() const { return _selectionHasGradient; }
  bool snapEnabled() const { return _snapEnabled; }
  void setSnapEnabled(bool enabled);
  bool isWriting() const { return _isWriting; }
  QRectF writingRect() const;

  Q_INVOKABLE void resetView();
  // The engine instancer builds each node; it is placed at the mapped canvas
  // position, in the canvas under it.
  void dropItem(const QString &descriptor, qreal viewportX,
                qreal viewportY) override;
  // Each item is shown in the canvas a drop would put it in, drawn by the
  // editor over that canvas rather than into it, so no output shows it.
  void beginDropPreview(const QString &descriptor, qreal viewportX,
                        qreal viewportY) override;
  void endDropPreview() override;

  // Edit mode: arrow-key nudge of the active editor's selected points. dirX and
  // dirY are -1/0/1 in screen orientation (up = +screen); fine uses a smaller
  // step. Delete removes them where the editor supports it, and the chosen
  // colour in Gradient mode.
  Q_INVOKABLE void nudgeEditSelection(int dirX, int dirY, bool fine);
  Q_INVOKABLE void deleteEditSelection();
  Q_INVOKABLE void selectAllEditPoints();
  // Gradient mode: the answer to gradientColorRequested.
  Q_INVOKABLE void setGradientColor(const QColor &color);

  // Pen mode: whether a path is being drawn, being done with it as it is, and
  // taking its last point back.
  Q_INVOKABLE bool isDrawingPath() const;
  Q_INVOKABLE void finishPath();
  Q_INVOKABLE void takeBackPathPoint();
  // Lets go of the shape or text that is dragged out just now; false without.
  Q_INVOKABLE bool cancelDrawing();

  Q_INVOKABLE void writeText(const QString &text);
  Q_INVOKABLE void finishWriting();

signals:
  // Another one is to be chosen for this colour of the gradient.
  void gradientColorRequested(const QColor &color);
  void viewChanged();
  void toolModeChanged();
  void selectionEditableChanged();
  void selectionCroppableChanged();
  void selectionHasGradientChanged();
  void snapEnabledChanged();
  void writingChanged();
  void writingRectChanged();
  // With what the layer says until now.
  void writingStarted(const QString &text);

protected:
  // A double-click on a croppable picture crops it, and one while cropping is
  // done, the way a slide editor has it; on a text it is written. In Edit and
  // Gradient mode it is theirs, and in Pen mode the path is done.
  void mouseDoubleClickEvent(QMouseEvent *e) override;
  bool event(QEvent *e) override;
  void onViewportResized(uint32_t w, uint32_t h) override;
  void onHoverLeft() override;
  void onHoverMoved(float x, float y) override;
  std::function<size_t()> pointerFeedback() const override;
  void onAfterMousePress(const PhMouseButtonEvent &event,
                         bool consumed) override;
  void onAfterMouseMove() override;
  void onAfterMouseRelease(const PhMouseButtonEvent &event) override;
  void onMarqueeFinished(const QRectF &rect, uint32_t modifiers) override;
  void onAfterWheelScroll() override;
  void onNavDragBegin() override;
  void onNavDrag(NavTool tool, float dx, float dy) override;
  void onRuntimeChanged() override;
  void
  onObjectDirectoryChanged(const PhSceneObjectDirectory &directory) override;
  void refreshRenderRequest() override { updateRuntimeRenderRequest(); }
  void onPreRender() override;
  std::optional<PhDropTarget> dropTarget() const override {
    return _hasSceneComposite ? std::optional(PhDropTarget::SceneComposite)
                              : std::nullopt;
  }
  // Made where the click was, into the canvas there, as a drop would be.
  std::optional<PhSceneKind> presetKind() const override {
    return _hasSceneComposite ? std::optional(PhSceneKind::SceneComposite)
                              : std::nullopt;
  }
  void addObjectAt(const QString &presetId, const QPointF &at,
                   const std::string &parentId) override;
  void pickForContextMenu(const QPointF &at) override;
  void sendDropPreviewMove() override;
  void doRender() override;
  QSGNode *doUpdatePaintNode(QSGNode *oldNode) override;
  // As large as before, unless all of it is kept in view.
  qreal scaleBetween(const QSizeF &from, const QSizeF &to) const override {
    return _isViewFitted ? fittedScale(_fittedSize, from, to) : 1.0;
  }
  QSizeF roomToGrow() const override {
    return _isViewFitted ? QSizeF(1.0, 1.0) : QSizeF(1.3, 1.3);
  }
  void doInvalidateSceneGraph() override;

private:
  QPointF viewportToWorld(const QPointF &vp) const;
  // Where `count` items let go of at viewport point `at` land, in world space:
  // the later ones a step down-right, so a set does not land in one stack.
  std::vector<PhVector2f> dropPoints(const QPointF &at, size_t count) const;
  // Puts `made` -- or, given drop preview holders, what they hold -- where
  // viewport point `at` lands, each last among the children of `parentId`
  // (empty or gone: the canvas there, see dropParent), as one undo step, and
  // selects it.
  void insertAt(std::shared_ptr<std::vector<std::unique_ptr<PhLayer>>> made,
                std::vector<std::string> holderIds, const QPointF &at,
                std::string parentId = {});
  // The drop preview's holders, one per item in dragged order
  // (_dropPreviewId is the first).
  std::vector<std::string> _dropPreviewHolderIds;
  void setSelectedNodeId(std::string objectId);
  void reflectSelection(const PhSelectionModel::Selection &selection) override;
  void refreshViewState(bool notify = true);
  void updateRuntimeRenderRequest();

  // Overlay attachment: the gizmo in Select mode, the node's shape editor in
  // Edit mode, the tool of Crop and Gradient mode. Detach always removes all of
  // them, so a mode or selection change never leaves a stale overlay behind.
  void detachOverlays();
  void attachOverlay(const std::string &nodeId);
  // The tool of a mode that has one of its own, made when it is first needed.
  std::shared_ptr<PhShapeEditLayerComponent> modeTool();
  // The pen on the scene, and off it, done with what it was drawing.
  void attachPen();
  void detachPen();
  // Has the pen do something and selects the layer it is done with, if any.
  void
  runPen(std::function<void(PhPenLayerComponent &, PhSceneComposite &)> run);
  // Whether the tool draws something new, and picks nothing.
  bool isDrawingTool() const;
  // The tool of the modes from Rectangle on, on the scene and off it.
  void attachBoxTool();
  void detachBoxTool();
  // Selects what it made, if anything.
  void takeDrawn();
  void beginWriting(const std::string &layerId, bool isNew);
  void showWritingAt(const PhRectf &world);
  // Reflected name of the editor for `nodeId`'s shape provider, empty when it
  // has none. Runs in a scene task, so it is only called from one.
  static std::string editComponentTypeFor(PhSceneComposite &scene,
                                          const std::string &nodeId);
  void setSelectionEditable(bool editable);
  void setSelectionCroppable(bool croppable);
  void setSelectionHasGradient(bool has);
  // Push the snap switch onto the scene, which is where every drag reads it.
  // Also called when a scene is attached, so a switched-off toggle survives
  // opening another scene.
  void pushSnapEnabled();

  PhSceneFrameNode *_sceneNode = nullptr;

  // What a left press on the node `hitId` (empty: nothing, `canvas`: a canvas)
  // does to the selection, once the scene has said what was under it.
  void pressSelect(const QPointF &pressPos, bool toggle,
                   const std::string &hitId, bool canvas);
  // A press whose selection waits for the release: it applies only if the
  // press did not turn into a drag (a marquee, or moving the set).
  void deferClick(const QPointF &pressPos, const std::string &hitId,
                  bool toggle);
  void finishClick(const QPointF &releasePos);
  bool _clickPending = false;
  QPointF _clickPos;
  std::string _clickId;
  bool _clickToggle = false;

  bool _hasSceneComposite = false;
  // Every selected node is outlined; the active one carries the gizmo.
  std::vector<std::string> _selectedObjectIds;
  std::string _selectedObjectId;
  bool _pendingViewFit = false;
  float _viewZoom = 1.0f;
  QPointF _viewOffset{0.0, 0.0};
  bool _isViewFitted = false;
  QSizeF _fittedSize;

  ToolMode _toolMode = Select;
  bool _selectionEditable = false;
  bool _selectionCroppable = false;
  bool _selectionHasGradient = false;
  bool _snapEnabled = true;

  std::shared_ptr<PhTransformGizmoLayerComponent> _gizmoComponent;
  // The shape editor for the current selection, rebuilt whenever the selected
  // node's editable component changes. Held through the base interface: the
  // view never names a concrete editor.
  std::shared_ptr<PhShapeEditLayerComponent> _editComponent;
  // One for the view, moved to whichever node is cropped, as the gizmo is.
  std::shared_ptr<PhCropEditLayerComponent> _cropComponent;
  std::shared_ptr<PhGradientEditLayerComponent> _gradientComponent;
  std::shared_ptr<PhPenLayerComponent> _penComponent;
  std::shared_ptr<PhBoxToolLayerComponent> _boxTool;
  // Its own part is the scene's, as those are.
  std::shared_ptr<PhTextWriting> _writing;
  bool _isWriting = false;
  std::string _writtenId;
  QRectF _writingAt; // in the world, Y up: its bottom is the upper side
  std::shared_ptr<PhCanvasControllerLayerComponent> _canvasController;
};
