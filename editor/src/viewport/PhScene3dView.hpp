#pragma once

#include "common/PhSelectionModel.hpp"
#include "viewport/PhSceneFrameNode.hpp"
#include "viewport/PhSceneView.hpp"
#include <math/PhQuaternion.hpp>
#include <math/PhVector.hpp>
#include <render/PhShadingMode.hpp>
#include <render/PhViewQuality.hpp>
#include <scene/3d/components/PhCameraControllerComponent3d.hpp>
#include <scene/3d/components/PhTransformGizmoComponent3d.hpp>

#include <QPointF>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>
#include <QVariantList>
#include <string>

class PhScene3d;
class PhNode3d;
class PhCameraComponent3d;

class PH_EDITOR_API PhScene3dView : public PhSceneView {
  Q_OBJECT
  QML_NAMED_ELEMENT(PhScene3dView)
  Q_PROPERTY(
      int gizmoMode READ gizmoMode WRITE setGizmoMode NOTIFY gizmoModeChanged)
  Q_PROPERTY(bool orthographic READ isOrthographic WRITE setOrthographic NOTIFY
                 projectionChanged)
  Q_PROPERTY(int shadingMode READ shadingMode WRITE setShadingMode NOTIFY
                 shadingModeChanged)
  Q_PROPERTY(int quality READ quality WRITE setQuality NOTIFY qualityChanged)

public:
  // Mirrors PhCameraControllerComponent3d::ViewPreset for QML.
  enum ViewPreset { Front, Back, Left, Right, Top, Bottom };
  Q_ENUM(ViewPreset)

  // Mirrors PhShadingMode for QML.
  enum Shading { Full, Simple, Wireframe, Solid };
  Q_ENUM(Shading)

  // Mirrors PhViewQuality for QML.
  enum Quality { Auto, High, Fast };
  Q_ENUM(Quality)

  explicit PhScene3dView(QQuickItem *parent = nullptr);
  ~PhScene3dView() override;

  void setSceneId(std::string sceneId);
  void clearScene() override;

  void setCameraNodeId(std::string objectId);
  void setTargetPosition(const PhVector3f &pos);

  int gizmoMode() const;
  void setGizmoMode(int mode);

  bool isOrthographic() const { return _orthographic; }
  void setOrthographic(bool orthographic);

  int shadingMode() const { return static_cast<int>(_shadingMode); }
  void setShadingMode(int mode);

  int quality() const { return static_cast<int>(_quality); }
  void setQuality(int quality);

  // Snap the editor camera to an axis-aligned vantage (a ViewPreset value).
  Q_INVOKABLE void setViewPreset(int preset);

  // Navigation gizmo. navGizmoAxes() projects the six world axes through the
  // current camera orientation and returns, per axis, a screen-space direction
  // (nx, ny in [-1,1]), a depth for front/back sorting, plus label/color/preset
  // metadata — everything the QML overlay needs to place its balls. The orbit
  // pair mirrors a gizmo drag onto the camera controller.
  Q_INVOKABLE QVariantList navGizmoAxes() const;
  Q_INVOKABLE void beginNavOrbit();
  Q_INVOKABLE void navOrbit(qreal dxPixels, qreal dyPixels);
  // Discrete keyboard orbit (numpad 2/4/6/8): rotate the current view by exact
  // angles in degrees, yaw = horizontal, pitch = vertical.
  Q_INVOKABLE void orbitStep(qreal yawDegrees, qreal pitchDegrees);
  // Editor camera persistence. The cached state is refreshed (asynchronously,
  // via the scene thread) after every camera-moving interaction; restore pushes
  // a saved position/pivot back onto the editor camera node.
  bool hasCameraState() const { return _cameraStateValid; }
  PhVector3f cameraPosition() const { return _cameraStatePos; }
  PhVector3f cameraTarget() const { return _cameraStateTarget; }
  void applyCameraState(const PhVector3f &position, const PhVector3f &target);

  // Each dropped item lands where the cursor points into the scene (see
  // PhScene3d::placementPoint), at the top of the scene root, and the set is
  // selected -- what dropping it on the scene's outliner row does, put where
  // it was aimed.
  //
  // A material is the exception: it makes nothing, it goes onto the mesh
  // under the cursor (PhScene3d::pickMaterialSlot), into the slot that part
  // of the mesh is drawn with -- or every slot while Alt is held. One undo
  // step; the selection stays as it was.
  bool canDropItem(const QString &descriptor) const override;
  void dropItem(const QString &descriptor, qreal viewportX,
                qreal viewportY) override;
  // Placed as a drop would be; also left out of the simulation. A material
  // is shown on the mesh it would go to, and taken off again when the cursor
  // moves on or the drag ends elsewhere.
  void beginDropPreview(const QString &descriptor, qreal viewportX,
                        qreal viewportY) override;
  void endDropPreview() override;

signals:
  void gizmoModeChanged();
  void projectionChanged();
  void shadingModeChanged();
  void qualityChanged();
  void cameraStateChanged();

protected:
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
  void onNavDragEnd() override;
  void onRuntimeChanged() override;
  void refreshRenderRequest() override { updateRuntimeRenderRequest(); }
  std::optional<PhDropTarget> dropTarget() const override {
    return _hasScene3d ? std::optional(PhDropTarget::Scene3d) : std::nullopt;
  }
  void sendDropPreviewMove() override;
  bool hasDropPreview() const override {
    return PhSceneView::hasDropPreview() || _materialDrag;
  }
  // Made where the click points into the scene, as a drop would be.
  std::optional<PhSceneKind> presetKind() const override {
    return _hasScene3d ? std::optional(PhSceneKind::Scene3d) : std::nullopt;
  }
  void addObjectAt(const QString &presetId, const QPointF &at,
                   const std::string &parentId) override;
  void pickForContextMenu(const QPointF &at) override;
  void doRender() override;
  QSGNode *doUpdatePaintNode(QSGNode *oldNode) override;
  // What a lens sees goes by the height: there is more only at the sides.
  QSizeF roomToGrow() const override { return {1.3, 1.0}; }
  void doInvalidateSceneGraph() override;

private:
  void setSelectedNodeId(std::string objectId);
  void reflectSelection(const PhSelectionModel::Selection &selection) override;
  void updateRuntimeRenderRequest();
  // While the scene has this view's input: what a pointer in it is seen
  // through (PhScene3d::setPointerView).
  void sharePointerView();
  // Snapshot the camera pose the next orbit / pan / zoom drag is measured from.
  void beginCameraGesture();
  // Push the user's navigation preferences into the camera controller.
  void applyViewportSettings();
  uint64_t _settingsCallback = 0;
  // Reads the editor camera's current position/pivot off the scene thread and
  // caches it on the GUI thread, emitting cameraStateChanged() so the session
  // can be persisted.
  void captureCameraState();

  // The material being dragged over the view, while its preview is up (see
  // PhScene3dView.cpp). Made here; read and written on the scene thread only.
  struct MaterialDrag;
  std::shared_ptr<MaterialDrag> _materialDrag;
  void dropMaterial(std::shared_ptr<MaterialDrag> drag, const QPointF &at);
  // Puts `made` -- or, given a drop preview's id, what the preview holds --
  // where viewport point `at` aims (PhScene3d::placementPoint), first among
  // the children of `parentId` (empty or gone: the scene root), as one undo
  // step, and selects it.
  void insertAt(std::shared_ptr<std::vector<std::unique_ptr<PhNode3d>>> made,
                std::string previewId, const QPointF &at,
                std::string parentId = {});

  PhSceneFrameNode *_node = nullptr;
  bool _hasScene3d = false;

  std::string _cameraNodeId;
  std::string _cameraComponentId;
  std::shared_ptr<PhCameraControllerComponent3d> _cameraComponent;

  // Every selected node is outlined; the active one carries the gizmo.
  std::vector<std::string> _selectedObjectIds;
  std::string _selectedObjectId;
  std::shared_ptr<PhTransformGizmoComponent3d> _gizmoComponent;
  int _gizmoMode = 0;
  // Mirrors the editor camera's projection for the toolbar. The camera node is
  // born perspective, so this resets with it.
  bool _orthographic = false;
  PhShadingMode _shadingMode = PhShadingMode::Full;
  PhViewQuality _quality = PhViewQuality::Auto;

  // Cached editor camera state (GUI thread), kept in sync with the scene-thread
  // camera node so the view can be saved/restored per scene.
  PhVector3f _cameraStatePos;
  PhVector3f _cameraStateTarget;
  PhQuaternionf _cameraStateRot = PhQuaternionf::Identity();
  bool _cameraStateValid = false;

  // True while a plain (non-gizmo) left/middle drag is orbiting/panning the
  // camera, so the nav gizmo orientation can be refreshed live.
  bool _cameraDragging = false;

  // Click-to-select: a plain left press the gizmo did not take picks on
  // release when it did not travel, and drags out a marquee when it did.
  // Press position is in logical viewport pixels.
  QPointF _pressPos;
  bool _pressForSelect = false;
};
