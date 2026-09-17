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
#include "PhProjectorComponent3d.hpp"
#include "PhScene2d.hpp"
#include "PhScene2dRenderer.hpp"
#include "PhScene3d.hpp"
#include "PhScene3dRenderer.hpp"
#include "PhSceneRuntime.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

namespace {

using Json = nlohmann::json;

const PhColor kClear(0.12f, 0.12f, 0.13f, 1.0f);

Json vec(const PhVector3f &v) {
  return {{"x", v.x()}, {"y", v.y()}, {"z", v.z()}};
}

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

Json eyeOf(const PhNode3d &node) {
  const PhMatrix4f world = node.getWorldMatrix();
  const PhVector3f position(world(0, 3), world(1, 3), world(2, 3));
  PhVector3f forward(world(0, 2), world(1, 2), world(2, 2));
  PhVector3f up(world(0, 1), world(1, 1), world(2, 1));
  return {{"position", vec(position)},
          {"forward", vec(forward.normalized())},
          {"up", vec(up.normalized())}};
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
  Json source;

  if (request.position && request.target) {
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
      aspect = projector->getAspectRatio();
      eye->setPerspective(projector->getFieldOfView(), aspect,
                          projector->getNearPlane(), projector->getFarPlane());
      eye->setLensShift(projector->getLensShift());
    } else {
      rig->transform().setPosition(*request.position);
      rig->transform().lookAt(*request.target);
      aspect = 16.0f / 9.0f;
      eye->setPerspective(request.fieldOfView, aspect, 0.01f, 1000.0f);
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
  result.view = eyeNode ? eyeOf(*eyeNode) : Json::object();
  result.view["source"] = source;
  if (panoramic) {
    result.view["projection"] = "panoramic";
  } else {
    const bool ortho = camera->getProjectionType() ==
                       PhCameraComponent3d::ProjectionType::Orthographic;
    result.view["projection"] = ortho ? "orthographic" : "perspective";
    result.view["fieldOfView"] = camera->getFieldOfView();
    result.view["aspect"] = aspect;
    const PhVector2f shift = camera->getLensShift();
    result.view["lensShift"] = {{"x", shift.x()}, {"y", shift.y()}};
  }
  return result;
}

PhSceneCaptureResult captureCanvas(PhScene2d &scene, PhNode2d &node) {
  PhSceneCaptureResult result;
  auto *canvas = node.getComponent<PhCanvasComponent2d>();
  if (!canvas) {
    result.error = node.getId() + " is not a canvas or output";
    return result;
  }
  auto *gpu = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  PhGpuDevice *device = gpu ? gpu->getDevice() : nullptr;
  if (!device) {
    result.error = "no GPU device";
    return result;
  }

  std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
  // The canvases an output shows are drawn first, as the output path does.
  if (auto cb = device->acquireCommandBuffer()) {
    scene.renderSourceCanvases(*cb);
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
  // An output facing a device that speaks BGRA draws in BGRA.
  if (texture->format() == PhGpuTextureFormat::BGRA8)
    for (size_t i = 0, n = image->totalBytes(); i + 3 < n; i += 4)
      std::swap(image->data()[i], image->data()[i + 2]);
  result.image = std::move(image);
  result.view = {{"source", node.getId()},
                 {"canvas", node.getName()},
                 {"width", width},
                 {"height", height}};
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
  if (request.region) {
    region = *request.region;
    if (region.isEmpty()) {
      PhSceneCaptureResult result;
      result.error = "the region has no area";
      return result;
    }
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
  result.view = {{"source", request.region ? "region" : "editor"},
                 {"region",
                  {{"x", region.x()},
                   {"y", region.y()},
                   {"width", region.width()},
                   {"height", region.height()}}},
                 {"note", "+y is up: the top row of the image is region.y + "
                          "region.height"}};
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
                 "SceneServer.getObjectDirectory and graph_port_value";
  return result;
}
