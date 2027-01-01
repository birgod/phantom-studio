#pragma once

#include "common/PhSelectionModel.hpp"
#include "viewport/PhSceneFrameNode.hpp"
#include "viewport/PhSceneView.hpp"
#include <math/PhVector.hpp>
#include <scene/2d/components/PhTransformGizmoComponent2d.hpp>
#include <scene/2d/components/PhViewControllerComponent2d.hpp>

#include <QPointF>
#include <memory>
#include <string>
#include <vector>

class PhNode2d;
class PhScene2d;

// The editor's view of a 2D scene: pan and zoom (PhViewControllerComponent2d),
// select by click and rectangle, move, turn and stretch the selection with the
// gizmo (PhTransformGizmoComponent2d on the active node), and drop textures in
// as sprites where they are let go.
class PH_EDITOR_API PhScene2dView : public PhSceneView {
  Q_OBJECT
  QML_NAMED_ELEMENT(PhScene2dView)
  // Screen pixels per world unit, and the world point in the middle.
  Q_PROPERTY(float viewScale READ viewScale NOTIFY viewChanged)
  Q_PROPERTY(QPointF viewCenter READ viewCenter NOTIFY viewChanged)
  // PhTransformGizmoMode: 0 translate, 1 rotate, 2 scale (as the 3D view).
  Q_PROPERTY(
      int gizmoMode READ gizmoMode WRITE setGizmoMode NOTIFY gizmoModeChanged)

public:
  explicit PhScene2dView(QQuickItem *parent = nullptr);
  ~PhScene2dView() override;

  void setSceneId(std::string sceneId);
  void clearScene() override;

  float viewScale() const { return _viewScale; }
  QPointF viewCenter() const { return _viewCenter; }
  // Whether all of the scene is kept in view (PhScene2d::fitView).
  bool isViewFitted() const { return _isViewFitted; }
  int gizmoMode() const { return _gizmoMode; }
  void setGizmoMode(int mode);

  // Everything drawn, and the cameras' frames, in view.
  Q_INVOKABLE void resetView();

  void dropItem(const QString &descriptor, qreal viewportX,
                qreal viewportY) override;

signals:
  void viewChanged();
  void gizmoModeChanged();

protected:
  void onViewportResized(uint32_t w, uint32_t h) override;
  void onAfterMousePress(const PhMouseButtonEvent &event,
                         bool consumed) override;
  void onAfterMouseMove() override;
  void onHoverMoved(float x, float y) override;
  std::function<size_t()> pointerFeedback() const override;
  void onAfterMouseRelease(const PhMouseButtonEvent &event) override;
  void onMarqueeFinished(const QRectF &rect, uint32_t modifiers) override;
  void onAfterWheelScroll() override;
  void onNavDragBegin() override;
  void onNavDrag(NavTool tool, float dx, float dy) override;
  void onRuntimeChanged() override;
  void refreshRenderRequest() override { updateRuntimeRenderRequest(); }
  std::optional<PhDropTarget> dropTarget() const override {
    return _hasScene ? std::optional(PhDropTarget::Scene2d) : std::nullopt;
  }
  std::optional<PhSceneKind> presetKind() const override {
    return _hasScene ? std::optional(PhSceneKind::Scene2d) : std::nullopt;
  }
  void addObjectAt(const QString &presetId, const QPointF &at,
                   const std::string &parentId) override;
  void pickForContextMenu(const QPointF &at) override;
  void doRender() override {}
  QSGNode *doUpdatePaintNode(QSGNode *oldNode) override;
  // As large as before, unless all of it is kept in view.
  qreal scaleBetween(const QSizeF &from, const QSizeF &to) const override {
    return _isViewFitted ? fittedScale(_fittedSize, from, to) : 1.0;
  }
  QSizeF roomToGrow() const override {
    return _isViewFitted ? QSizeF(1.0, 1.0) : QSizeF(1.3, 1.3);
  }
  void doInvalidateSceneGraph() override { _sceneNode = nullptr; }
  void reflectSelection(const PhSelectionModel::Selection &selection) override;

private:
  // Where view pixel `at` is in the world, as the view last heard it.
  PhVector2f viewportToWorld(const QPointF &at) const;
  // Puts `made` where view pixel `at` lands, under `parentId` (empty: the
  // root), as one step to undo, and selects them.
  void insertAt(std::shared_ptr<std::vector<std::unique_ptr<PhNode2d>>> made,
                const QPointF &at, std::string parentId = {});
  void setActiveNode(std::string objectId);
  void refreshViewState(bool notify = true);
  void updateRuntimeRenderRequest();
  // A press on `hitId` (empty: nothing) once the scene has said what was there.
  void pressSelect(const QPointF &pressPos, bool toggle,
                   const std::string &hitId);
  // A press whose selection waits for the release: it applies only if the
  // press did not turn into a drag.
  void deferClick(const QPointF &pressPos, const std::string &hitId,
                  bool toggle);
  void finishClick(const QPointF &releasePos);

  PhSceneFrameNode *_sceneNode = nullptr;
  bool _hasScene = false;
  bool _pendingViewFit = false;
  float _viewScale = 100.0f;
  QPointF _viewCenter{0.0, 0.0};
  bool _isViewFitted = false;
  QSizeF _fittedSize;
  std::vector<std::string> _selectedIds;
  std::string _activeId;
  bool _clickPending = false;
  QPointF _clickPos;
  std::string _clickId;
  bool _clickToggle = false;
  std::shared_ptr<PhViewControllerComponent2d> _controller;
  int _gizmoMode = 0;
  std::shared_ptr<PhTransformGizmoComponent2d> _gizmo;
};
