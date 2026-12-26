#include "viewport/PhCameraPreview.hpp"

#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhPanoramicCameraComponent3d.hpp>
#include <scene/3d/components/PhUvCameraComponent3d.hpp>
#include <scene/PhCameraFeed.hpp>

#include <QCoreApplication>
#include <QPointer>
#include <QQmlEngine>

PhCameraPreview::PhCameraPreview(QQuickItem *parent) : PhSceneView(parent) {
  // Passive. The base class takes every button and hover so a viewport can be
  // navigated; a preview is something you look at, and the scene does not
  // filter input by viewport, so anything this sent would reach the components
  // as if the main view had sent it.
  setAcceptedMouseButtons(Qt::NoButton);
  setAcceptHoverEvents(false);
}

PhCameraPreview::~PhCameraPreview() = default;

void PhCameraPreview::setSceneId(std::string sceneId) {
  PhSceneView::setSceneId(std::move(sceneId));
  // The scene changed under the selection; whatever camera was resolved belongs
  // to the old one.
  _selectedNodeId.clear();
  resolveCamera({});
}

void PhCameraPreview::clearScene() { setSceneId({}); }

void PhCameraPreview::reflectSelection(
    const PhSelectionModel::Selection &selection) {
  std::string nodeId;
  if (selection.kind == PhSelectionModel::Kind::Node &&
      selection.isForSceneId(baseSceneId()))
    nodeId = selection.activeId();
  if (nodeId == _selectedNodeId)
    return;
  _selectedNodeId = nodeId;
  resolveCamera(_selectedNodeId);
}

void PhCameraPreview::resolveCamera(std::string nodeObjectId) {
  if (nodeObjectId.empty() || baseSceneId().empty()) {
    if (_cameraComponentId.empty())
      return;
    _cameraComponentId.clear();
    _cameraName.clear();
    updateRuntimeRenderRequest();
    emit cameraChanged();
    return;
  }

  QPointer<PhCameraPreview> preview(this);
  const std::string sceneId = baseSceneId();
  runSceneTask([preview, sceneId, nodeObjectId](PhScene &scene) {
    if (scene.sceneType() != PhScene::SceneType::Scene3D)
      return;
    auto &scene3d = static_cast<PhScene3d &>(scene);
    auto *node = dynamic_cast<PhNode3d *>(scene3d.findObjectById(nodeObjectId));
    auto *camera = node ? node->getComponent<PhCameraComponent3d>() : nullptr;
    // A panoramic camera is a different instrument, not a PhCameraComponent3d,
    // but it is still something on this node that produces a picture -- which
    // is all the preview asks of it.
    auto *panoramic = node && !camera
                          ? node->getComponent<PhPanoramicCameraComponent3d>()
                          : nullptr;
    auto *flat = node && !camera && !panoramic
                     ? node->getComponent<PhUvCameraComponent3d>()
                     : nullptr;

    std::string cameraId = camera      ? camera->id()
                           : panoramic ? panoramic->id()
                           : flat      ? flat->id()
                                       : std::string{};
    std::string name = node ? node->name() : std::string{};
    // A panorama's shape is its layout's, so the preview comes out 2:1 for an
    // equirectangular and square for a dome -- the frame says which one it is
    // before the picture does.
    const qreal aspect = camera      ? camera->aspectRatio()
                         : panoramic ? phEnvLayoutAspect(panoramic->layout())
                         : flat      ? flat->aspectRatio()
                                     : 16.0f / 9.0f;
    // The scene's own background, not the viewport's. What the editor paints
    // behind the grid is the editor's choice; what a camera renders behind the
    // geometry is the scene's, and the preview is showing the camera.
    const PhColor clearColor = scene3d.clearColor();

    if (!preview)
      return;
    QMetaObject::invokeMethod(
        preview,
        [preview, sceneId, nodeObjectId, cameraId, name, aspect, clearColor] {
          if (!preview || preview->baseSceneId() != sceneId ||
              preview->_selectedNodeId != nodeObjectId)
            return;
          preview->_cameraComponentId = cameraId;
          preview->_cameraName = QString::fromStdString(name);
          preview->_cameraAspect = aspect > 0.0 ? aspect : 16.0 / 9.0;
          preview->_clearColor = clearColor;
          preview->updateRuntimeRenderRequest();
          emit preview->cameraChanged();
          preview->update();
        },
        Qt::QueuedConnection);
  });
}

void PhCameraPreview::onViewportResized(uint32_t, uint32_t) {
  updateRuntimeRenderRequest();
}

void PhCameraPreview::onRuntimeChanged() { updateRuntimeRenderRequest(); }

void PhCameraPreview::onObjectDirectoryChanged(const PhSceneObjectDirectory &) {
  // Read from what the scene published with the directory, not asked of the
  // scene: asking is a task, and a task publishes another directory.
  const auto camera = PhCameraFeed::findCamera(_cameraComponentId);
  if (!camera || camera->width <= 0 || camera->height <= 0)
    return;
  const qreal aspect = qreal(camera->width) / qreal(camera->height);
  if (qFuzzyCompare(aspect, _cameraAspect))
    return;
  _cameraAspect = aspect;
  emit cameraChanged();
}

void PhCameraPreview::updateRuntimeRenderRequest() {
  PhSceneRenderRequest request;
  request.enabled = false;
  if (_cameraComponentId.empty()) {
    setRuntimeRenderRequest(std::move(request));
    return;
  }
  const qreal dpr = window() ? window()->effectiveDevicePixelRatio() : 1.0;
  const QSize renderSize = (QSizeF(width(), height()) * dpr).toSize();
  request.width = renderSize.width();
  request.height = renderSize.height();
  request.clearColor = _clearColor;
  request.cameraId = _cameraComponentId;
  // Runtime view: the point of the preview is what this camera produces, so it
  // carries none of the editor's grid, gizmos or selection outline.
  request.editorView = false;
  request.enabled = request.width > 0 && request.height > 0;
  setRuntimeRenderRequest(std::move(request));
}

QSGNode *PhCameraPreview::doUpdatePaintNode(QSGNode *oldNode) {
  auto *node = static_cast<PhSceneFrameNode *>(oldNode);
  if (!node) {
    node = new PhSceneFrameNode(this);
    _node = node;
  }
  node->sync(latestRuntimeFrame(), boundingRect(), sharedSurface());
  return node;
}

static void registerQmlTypes_PhCameraPreview() {
  qmlRegisterType<PhCameraPreview>("Phantom", 1, 0, "PhCameraPreview");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhCameraPreview)
