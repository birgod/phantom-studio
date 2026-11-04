#include "PhSceneCapture.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhCanvasComponent2d.hpp"
#include "PhEngine.hpp"
#include "PhEnvironmentMap.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhNode2d.hpp"
#include "PhNode3d.hpp"
#include "PhObjectRegistry.hpp"
#include "PhPanoramicCameraComponent3d.hpp"
#include "PhPostProcessChain.hpp"
#include "PhProjectorComponent3d.hpp"
#include "PhReflection.hpp"
#include "PhScene2d.hpp"
#include "PhScene2dRenderer.hpp"
#include "PhScene3d.hpp"
#include "PhScene3dRenderer.hpp"
#include "PhSceneRuntime.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <optional>

namespace {

const PhColor kClear(0.12f, 0.12f, 0.13f, 1.0f);

// Width and height for a view of this aspect whose longest side is `size`.
std::pair<int, int> sizeFor(float aspect, int size) {
  size = std::clamp(size, 64, 2048);
  if (!(aspect > 0.0f))
    aspect = 1.0f;
  if (aspect >= 1.0f)
    return {size, std::max(1, static_cast<int>(std::lround(size / aspect)))};
  return {std::max(1, static_cast<int>(std::lround(size * aspect))), size};
}

std::shared_ptr<PhImage> copyOf(const PhImage *frame) {
  if (!frame || !frame->isValid())
    return nullptr;
  auto out = std::make_shared<PhImage>(frame->width(), frame->height(),
                                       frame->format());
  std::memcpy(out->data(), frame->data(), frame->totalBytes());
  return out;
}

void setEye(PhSceneCaptureResult &result, const PhNode3d &node) {
  const PhMatrix4f world = node.getWorldMatrix();
  result.position = PhVector3f(world(0, 3), world(1, 3), world(2, 3));
  result.forward =
      PhVector3f(world(0, 2), world(1, 2), world(2, 2)).normalized();
  result.up = PhVector3f(world(0, 1), world(1, 1), world(2, 1)).normalized();
}

PhSceneCaptureResult capture3d(PhScene3d &scene,
                               const PhSceneCaptureRequest &request,
                               const std::vector<PhSceneRenderRequest> &views) {
  PhSceneCaptureResult result;
  PhCameraComponent3d *camera = nullptr;
  PhPanoramicCameraComponent3d *panoramic = nullptr;
  PhProjectorComponent3d *projector = nullptr;
  PhColor clear = kClear;
  float aspect = 0.0f;
  std::string source;

  if (request.isFreeView()) {
    source = "free";
  } else if (!request.viewId.empty()) {
    PhObject *object = PhObjectRegistry::resolve(request.viewId);
    camera = dynamic_cast<PhCameraComponent3d *>(object);
    panoramic = dynamic_cast<PhPanoramicCameraComponent3d *>(object);
    projector = dynamic_cast<PhProjectorComponent3d *>(object);
    if (auto *node = dynamic_cast<PhNode3d *>(object)) {
      camera = node->getComponent<PhCameraComponent3d>();
      panoramic =
          camera ? nullptr : node->getComponent<PhPanoramicCameraComponent3d>();
      projector = camera || panoramic
                      ? nullptr
                      : node->getComponent<PhProjectorComponent3d>();
    }
    if (!camera && !panoramic && !projector) {
      result.error = request.viewId +
                     " is not a camera, panoramic camera or projector, nor a "
                     "node holding one";
      return result;
    }
    source = request.viewId;
  } else {
    // The editor's own view: the camera a viewport is drawing from.
    for (const auto &view : views) {
      if (!view.editorView || !view.canvasId.empty() || view.cameraId.empty())
        continue;
      camera = dynamic_cast<PhCameraComponent3d *>(
          PhObjectRegistry::resolve(view.cameraId));
      if (camera) {
        aspect = view.height > 0 ? static_cast<float>(view.width) / view.height
                                 : 0.0f;
        clear = view.clearColor;
        break;
      }
    }
    if (!camera)
      camera = scene.getRuntimeCamera();
    if (!camera) {
      result.error = "no editor view or scene camera to look through";
      return result;
    }
    source = "editor";
  }

  // A view the scene has no camera for goes through one that never joins the
  // scene: capturing must not add a node the outliner, the file or undo would
  // see.
  std::unique_ptr<PhNode3d> rig;
  if (!camera && !panoramic) {
    rig = std::make_unique<PhNode3d>("SceneCaptureEye");
    auto eye = std::make_shared<PhCameraComponent3d>();
    rig->addComponent(eye);
    if (projector) {
      if (!projector->getNode()) {
        result.error = "the projector is not on a node";
        return result;
      }
      rig->transform() = PhTransformf(projector->getNode()->getWorldMatrix());
      eye->setResolution(projector->getResolution());
      aspect = eye->getAspectRatio();
      eye->setPerspective(projector->getFieldOfView(),
                          projector->getNearPlane(), projector->getFarPlane());
      eye->setLensShift(projector->getLensShift());
      eye->setPixelAspect(projector->getPixelAspect());
    } else {
      rig->transform().setPosition(request.position);
      rig->transform().lookAt(request.target);
      aspect = eye->getAspectRatio(); // the default resolution's, 16:9
      eye->setPerspective(request.fieldOfView, 0.01f, 1000.0f);
    }
    camera = eye.get();
  }

  if (panoramic)
    aspect = phEnvLayoutAspect(panoramic->getLayout());
  else if (!(aspect > 0.0f))
    aspect = camera->getAspectRatio();
  const auto [width, height] = sizeFor(aspect, request.size);

  PhScene3dRenderer renderer;
  renderer.setSize(width, height);
  renderer.setClearColor(clear);
  renderer.setPipelinedReadback(false);
  // FXAA as the camera's own feed has it. This renderer is single-sampled, so
  // an MSAA camera's edges show here without their anti-aliasing.
  if (camera)
    renderer.postProcess().setFxaaEnabled(camera->usesFxaa());
  bool ok = false;
  {
    std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
    ok = panoramic          ? renderer.render(scene, *panoramic)
         : request.overlays ? renderer.renderEditor(scene, *camera, {})
                            : renderer.render(scene, *camera);
    if (ok)
      result.image = copyOf(renderer.image());
  }
  if (!result.image) {
    result.error = "the scene did not render";
    return result;
  }

  const PhNode3d *eyeNode =
      panoramic ? panoramic->getNode() : camera->getNode();
  if (eyeNode)
    setEye(result, *eyeNode);
  result.source = source;
  if (panoramic) {
    result.projection = "panoramic";
  } else {
    const bool ortho = camera->getProjectionType() ==
                       PhCameraComponent3d::ProjectionType::Orthographic;
    result.projection = ortho ? "orthographic" : "perspective";
    result.fieldOfView = camera->getFieldOfView();
    result.aspect = aspect;
    result.lensShift = camera->getLensShift();
    result.pixelAspect = camera->getPixelAspect();
  }
  return result;
}

PhSceneCaptureResult captureCanvas(PhScene2d &scene, PhNode2d &node) {
  PhSceneCaptureResult result;
  auto *canvas = node.getComponent<PhCanvasComponent2d>();
  if (!canvas) {
    result.error = node.getId() + " is not a canvas";
    return result;
  }
  auto *gpu = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  PhGpuDevice *device = gpu ? gpu->getDevice() : nullptr;
  if (!device) {
    result.error = "no GPU device";
    return result;
  }

  std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
  // The canvases this one shows are drawn first, as the output path does.
  if (auto cb = device->acquireCommandBuffer()) {
    scene.renderCanvases(*cb);
    cb->submit(/*waitForIdle=*/false);
  }
  int width = 0, height = 0;
  std::shared_ptr<PhGpuTexture> texture =
      canvas->renderToTexture(width, height);
  auto cb = device->acquireCommandBuffer();
  if (!texture || width <= 0 || height <= 0 || !cb) {
    result.error = "the canvas did not render";
    return result;
  }
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
  if (!texture->download(*cb, image->data())) {
    result.error = "could not read the canvas back";
    return result;
  }
  result.image = std::move(image);
  result.source = node.getId();
  result.canvas = node.getName();
  return result;
}

PhSceneCaptureResult capture2d(PhScene2d &scene,
                               const PhSceneCaptureRequest &request) {
  // Canvases draw once per epoch; a new one makes this picture current even
  // when no viewport has drawn them this step (headless, say).
  scene.beginRenderEpoch();
  if (!request.viewId.empty()) {
    auto *node =
        dynamic_cast<PhNode2d *>(PhObjectRegistry::resolve(request.viewId));
    if (!node) {
      PhSceneCaptureResult result;
      result.error = request.viewId + " is not a node of a 2D scene";
      return result;
    }
    return captureCanvas(scene, *node);
  }

  // The world rectangle shown: the one asked for, or the editor's.
  PhRectf region;
  std::optional<PhMatrix4f> view;
  const bool regionAsked = !request.region.isEmpty();
  if (regionAsked) {
    region = request.region;
    const PhVector2f center = region.center();
    PhMatrix4f ortho = PhMatrix4f::Zero();
    ortho(0, 0) = 2.0f / region.width();
    ortho(1, 1) = 2.0f / region.height();
    ortho(2, 2) = 1.0f;
    ortho(3, 3) = 1.0f;
    ortho(0, 3) = -2.0f * center.x() / region.width();
    ortho(1, 3) = -2.0f * center.y() / region.height();
    view = ortho;
  } else {
    const float zoom = std::max(scene.getViewZoom(), 1e-6f);
    const float w = std::max(scene.getViewportWidth(), 1) / zoom;
    const float h = std::max(scene.getViewportHeight(), 1) / zoom;
    const float cx = -scene.getViewOffsetX() / zoom;
    const float cy = scene.getViewOffsetY() / zoom;
    region = PhRectf(cx - w * 0.5f, cy - h * 0.5f, w, h);
  }

  const auto [width, height] =
      sizeFor(region.width() / region.height(), request.size);
  PhScene2dRenderer renderer;
  renderer.setSize(width, height);
  renderer.setClearColor(scene.getClearColor());
  renderer.setPipelinedReadback(false);
  renderer.setView(view);
  renderer.setEditorOverlays(request.overlays);

  PhSceneCaptureResult result;
  {
    std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
    if (renderer.render(scene))
      result.image = copyOf(renderer.image());
  }
  if (!result.image) {
    result.error = "the scene did not render";
    return result;
  }
  result.source = regionAsked ? "region" : "editor";
  result.region = region;
  return result;
}

} // namespace

PhSceneCaptureResult
PhSceneCapture::capture(PhScene &scene, const PhSceneCaptureRequest &request,
                        const std::vector<PhSceneRenderRequest> &editorViews) {
  if (auto *scene3d = dynamic_cast<PhScene3d *>(&scene))
    return capture3d(*scene3d, request, editorViews);
  if (auto *scene2d = dynamic_cast<PhScene2d *>(&scene))
    return capture2d(*scene2d, request);
  PhSceneCaptureResult result;
  result.error = "only 3D and 2D scenes have a picture; a graph's state is in "
                 "SceneServer.getObjectDirectory, and what flows through a "
                 "port is the port's value";
  return result;
}

PH_REGISTRATION {
  PhType<PhSceneCaptureRequest>("SceneCaptureRequest")
      .module("Scene")
      .constructor<>()
      .property("sceneId", &PhSceneCaptureRequest::sceneId)
      .property("viewId", &PhSceneCaptureRequest::viewId)
      .property("position", &PhSceneCaptureRequest::position)
      .property("target", &PhSceneCaptureRequest::target)
      .property("fieldOfView", &PhSceneCaptureRequest::fieldOfView)
      .property("region", &PhSceneCaptureRequest::region)
      .property("size", &PhSceneCaptureRequest::size)
      .property("overlays", &PhSceneCaptureRequest::overlays);

  PhType<PhSceneCaptureResult>("SceneCaptureResult")
      .module("Scene")
      .constructor<>()
      .property("image", &PhSceneCaptureResult::image)
      .property("source", &PhSceneCaptureResult::source)
      .property("projection", &PhSceneCaptureResult::projection)
      .property("position", &PhSceneCaptureResult::position)
      .property("forward", &PhSceneCaptureResult::forward)
      .property("up", &PhSceneCaptureResult::up)
      .property("fieldOfView", &PhSceneCaptureResult::fieldOfView)
      .property("aspect", &PhSceneCaptureResult::aspect)
      .property("lensShift", &PhSceneCaptureResult::lensShift)
      .property("region", &PhSceneCaptureResult::region)
      .property("canvas", &PhSceneCaptureResult::canvas);
}
