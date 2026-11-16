#pragma once

#include "common/PhSelectionModel.hpp"
#include "viewport/PhSceneFrameNode.hpp"
#include "viewport/PhSceneView.hpp"
#include <core/PhColor.hpp>

#include <QString>
#include <string>

// What the selected camera sees, shown in the corner of the 3D viewport.
//
// A second view onto the same scene rather than an inset the engine composites:
// the runtime already keys render requests by viewport, so this costs one more
// request and no new engine concept. Where the picture goes, what frames it and
// when it appears are the editor's business and stay in QML.
//
// It renders as the runtime would -- no grid, no gizmos, no selection outline.
// A preview that showed the editor's furniture would not answer the question it
// is there for, which is what this camera will actually produce.
class PhCameraPreview : public PhSceneView {
  Q_OBJECT
  QML_NAMED_ELEMENT(PhCameraPreview)

  // True when the selection is a node carrying a camera. Bind visibility to it:
  // a preview of nothing is worse than no preview.
  Q_PROPERTY(bool active READ isActive NOTIFY cameraChanged)
  Q_PROPERTY(QString cameraName READ cameraName NOTIFY cameraChanged)
  // The camera's own aspect, for the caller to size itself by. The preview
  // adopts it rather than imposing one: the camera belongs to the scene, and
  // what it frames must not depend on how large a preview someone opened.
  Q_PROPERTY(qreal cameraAspect READ cameraAspect NOTIFY cameraChanged)

public:
  explicit PhCameraPreview(QQuickItem *parent = nullptr);
  ~PhCameraPreview() override;

  void setSceneId(std::string sceneId);
  void clearScene() override;

  bool isActive() const { return !_cameraComponentId.empty(); }
  QString cameraName() const { return _cameraName; }
  qreal cameraAspect() const { return _cameraAspect; }

signals:
  void cameraChanged();

protected:
  void onViewportResized(uint32_t w, uint32_t h) override;
  void onRuntimeChanged() override;
  // The camera's resolution can be edited while it is shown.
  void onObjectDirectoryChanged(const PhSceneObjectDirectory &) override;
  void refreshRenderRequest() override { updateRuntimeRenderRequest(); }
  void doRender() override {}
  QSGNode *doUpdatePaintNode(QSGNode *oldNode) override;
  void doInvalidateSceneGraph() override { _node = nullptr; }

private:
  void reflectSelection(const PhSelectionModel::Selection &selection) override;
  // Resolve the selected node's camera on the scene thread and report what was
  // found back to the GUI thread. Called on every selection change, so the
  // answer for "not a camera" is an empty id rather than a failure.
  void resolveCamera(std::string nodeObjectId);
  void updateRuntimeRenderRequest();

  PhSceneFrameNode *_node = nullptr;

  std::string _selectedNodeId;
  std::string _cameraComponentId;
  QString _cameraName;
  qreal _cameraAspect = 16.0 / 9.0;
  PhColor _clearColor;
};
