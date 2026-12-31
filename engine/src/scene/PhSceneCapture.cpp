#include "scene/PhSceneCapture.hpp"

#include "PhEngine.hpp"
#include "core/PhObjectRegistry.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhColorConvertBlit.hpp"
#include "render/PhEnvironmentMap.hpp"
#include "render/PhPostProcessChain.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/PhScene2d.hpp"
#include "scene/2d/PhScene2dRenderer.hpp"
#include "scene/2d/components/PhCameraComponent2d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dRenderer.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhPanoramicCameraComponent3d.hpp"
#include "scene/3d/components/PhProjectorComponent3d.hpp"
#include "scene/3d/components/PhUvCameraComponent3d.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/PhSceneCompositeRenderer.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"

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
  const PhMatrix4f world = node.worldMatrix();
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
  PhUvCameraComponent3d *flat = nullptr;
  PhProjectorComponent3d *projector = nullptr;
  PhColor clear = kClear;
  float aspect = 0.0f;
  std::string source;

  if (request.isFreeView()) {
    source = "free";
  } else if (!request.viewId.empty()) {
    PhObject *object = PhObjectRegistry::find(request.viewId).get();
    camera = dynamic_cast<PhCameraComponent3d *>(object);
    panoramic = dynamic_cast<PhPanoramicCameraComponent3d *>(object);
    projector = dynamic_cast<PhProjectorComponent3d *>(object);
    flat = dynamic_cast<PhUvCameraComponent3d *>(object);
    if (auto *node = dynamic_cast<PhNode3d *>(object)) {
      camera = node->getComponent<PhCameraComponent3d>();
      panoramic =
          camera ? nullptr : node->getComponent<PhPanoramicCameraComponent3d>();
      projector = camera || panoramic
                      ? nullptr
                      : node->getComponent<PhProjectorComponent3d>();
      flat = camera || panoramic || projector
                 ? nullptr
                 : node->getComponent<PhUvCameraComponent3d>();
    }
    if (!camera && !panoramic && !projector && !flat) {
      result.error = request.viewId +
                     " is not a camera, panoramic or UV camera or projector, "
                     "nor a node holding one";
      return result;
    }
    source = request.viewId;
  } else {
    // The editor's own view: the camera a viewport is drawing from.
    for (const auto &view : views) {
      if (!view.editorView || !view.canvasId.empty() || view.cameraId.empty())
        continue;
      camera = dynamic_cast<PhCameraComponent3d *>(
          PhObjectRegistry::find(view.cameraId).get());
      if (camera) {
        aspect = view.height > 0 ? static_cast<float>(view.width) / view.height
                                 : 0.0f;
        clear = view.clearColor;
        break;
      }
    }
    if (!camera)
      camera = scene.runtimeCamera();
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
  if (!camera && !panoramic && !flat) {
    rig = std::make_unique<PhNode3d>("SceneCaptureEye");
    auto eye = std::make_shared<PhCameraComponent3d>();
    rig->addComponent(eye);
    if (projector) {
      if (!projector->node()) {
        result.error = "the projector is not on a node";
        return result;
      }
      projector->aimEye(*rig, *eye);
      aspect = eye->aspectRatio();
    } else {
      rig->transform().setPosition(request.position);
      rig->transform().lookAt(request.target);
      aspect = eye->aspectRatio(); // the default resolution's, 16:9
      eye->setPerspective(request.fieldOfView, 0.01f, 1000.0f);
    }
    camera = eye.get();
  }

  if (panoramic)
    aspect = panoramic->aspectRatio();
  else if (flat)
    aspect = flat->aspectRatio();
  else if (!(aspect > 0.0f))
    aspect = camera->aspectRatio();
  const auto [width, height] = sizeFor(aspect, request.size);

  PhScene3dRenderer renderer;
  renderer.setSize(width, height);
  renderer.setClearColor(clear);
  renderer.setPipelinedReadback(false);
  renderer.setStandsAlone(true);
  // FXAA as the camera's own feed has it. This renderer is single-sampled, so
  // an MSAA camera's edges show here without their anti-aliasing.
  if (camera)
    renderer.postProcess().setFxaaEnabled(camera->usesFxaa());
  bool ok = false;
  {
    std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
    ok = panoramic          ? renderer.render(scene, *panoramic)
         : flat             ? renderer.render(scene, *flat)
         : request.overlays ? renderer.renderEditor(scene, *camera, {})
                            : renderer.render(scene, *camera);
    if (ok)
      result.image = copyOf(renderer.image());
  }
  if (!result.image) {
    result.error = "the scene did not render";
    return result;
  }

  const PhNode3d *eyeNode = panoramic ? panoramic->node()
                            : flat    ? flat->node()
                                      : camera->node();
  if (eyeNode)
    setEye(result, *eyeNode);
  result.source = source;
  if (panoramic) {
    result.projection = "panoramic";
  } else if (flat) {
    result.projection = "uv";
  } else {
    const bool ortho = camera->projectionType() ==
                       PhCameraComponent3d::ProjectionType::Orthographic;
    result.projection = ortho ? "orthographic" : "perspective";
    result.fieldOfView = camera->fieldOfView();
    result.aspect = aspect;
    result.lensShift = camera->lensShift();
    result.pixelAspect = camera->pixelAspect();
  }
  return result;
}

PhSceneCaptureResult captureCanvas(PhSceneComposite &scene, PhLayer &node) {
  PhSceneCaptureResult result;
  auto *canvas = node.getComponent<PhCanvasLayerComponent>();
  if (!canvas) {
    result.error = node.id() + " is not a canvas";
    return result;
  }
  auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
  PhGpuDevice *device = gpu ? gpu->device() : nullptr;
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
  // An HDR scene's canvas is linear light: the picture is the SDR one every
  // SDR output shows of it, converted on the GPU before it is read. One that
  // can be seen through is premultiplied, and an image is not.
  std::shared_ptr<PhGpuTexture> readable = texture;
  if (phIsFinerThan8Bits(texture->format()) ||
      canvas->backgroundColor().a < 1.0f) {
    auto sdr = device->newTexture();
    sdr->setType(PhGpuTextureType::Texture2D);
    sdr->setFormat(PhGpuTextureFormat::RGBA8);
    sdr->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
    sdr->setSize(static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    sdr->setMipLevels(1);
    auto sampler = PhColorConvertBlit::newSampler();
    if (!sdr->create() || !sampler ||
        !PhColorConvertBlit::draw(*cb, *texture, *sampler, *sdr,
                                  /*straight=*/true)) {
      result.error = "could not convert the canvas to SDR";
      return result;
    }
    readable = std::move(sdr);
  }
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
  if (!readable->download(*cb, image->data())) {
    result.error = "could not read the canvas back";
    return result;
  }
  result.image = std::move(image);
  result.source = node.id();
  result.canvas = node.name();
  return result;
}

PhSceneCaptureResult capture2d(PhSceneComposite &scene,
                               const PhSceneCaptureRequest &request) {
  // Canvases draw once per epoch; a new one makes this picture current even
  // when no viewport has drawn them this step (headless, say).
  scene.beginRenderEpoch();
  if (!request.viewId.empty()) {
    auto *node =
        dynamic_cast<PhLayer *>(PhObjectRegistry::find(request.viewId).get());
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
    const float zoom = std::max(scene.viewZoom(), 1e-6f);
    const float w = std::max(scene.viewportWidth(), 1) / zoom;
    const float h = std::max(scene.viewportHeight(), 1) / zoom;
    const float cx = -scene.viewOffsetX() / zoom;
    const float cy = scene.viewOffsetY() / zoom;
    region = PhRectf(cx - w * 0.5f, cy - h * 0.5f, w, h);
  }

  const auto [width, height] =
      sizeFor(region.width() / region.height(), request.size);
  PhSceneCompositeRenderer renderer;
  renderer.setSize(width, height);
  renderer.setClearColor(scene.clearColor());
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

// A free 2D scene (PhScene2d): what a camera of it sees, or a world rectangle
// -- the one asked for, or the editor's view -- drawn without a camera. The
// editor's view is read, not moved.
PhSceneCaptureResult captureScene2d(PhScene2d &scene,
                                    const PhSceneCaptureRequest &request) {
  PhSceneCaptureResult result;
  PhScene2dRenderer renderer;
  renderer.setPipelinedReadback(false);

  if (!request.viewId.empty()) {
    PhObject *object = PhObjectRegistry::find(request.viewId).get();
    auto *camera = dynamic_cast<PhCameraComponent2d *>(object);
    if (auto *node = dynamic_cast<PhNode2d *>(object))
      camera = node->getComponent<PhCameraComponent2d>();
    if (!camera) {
      result.error =
          request.viewId + " is not a 2D camera, nor a node holding one";
      return result;
    }
    const auto [width, height] = sizeFor(camera->aspect(), request.size);
    renderer.setSize(width, height);
    {
      std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
      if (renderer.render(scene, *camera))
        result.image = copyOf(renderer.image());
    }
    if (!result.image) {
      result.error = "the scene did not render";
      return result;
    }
    // What it sees, as a world rectangle: its picture's corners (around them,
    // for a camera turned on its node).
    const PhVector2i resolution = camera->resolution();
    const PhVector2f a = camera->pixelToWorld({0.0f, 0.0f});
    const PhVector2f b =
        camera->pixelToWorld({static_cast<float>(resolution.x()),
                              static_cast<float>(resolution.y())});
    const PhVector2f c =
        camera->pixelToWorld({static_cast<float>(resolution.x()), 0.0f});
    const PhVector2f d =
        camera->pixelToWorld({0.0f, static_cast<float>(resolution.y())});
    const PhVector2f lo(std::min({a.x(), b.x(), c.x(), d.x()}),
                        std::min({a.y(), b.y(), c.y(), d.y()}));
    const PhVector2f hi(std::max({a.x(), b.x(), c.x(), d.x()}),
                        std::max({a.y(), b.y(), c.y(), d.y()}));
    result.region = PhRectf(lo, hi - lo);
    result.source = request.viewId;
    return result;
  }

  const bool regionAsked = !request.region.isEmpty();
  PhRectf region = request.region;
  if (!regionAsked) {
    const float width = static_cast<float>(scene.viewportWidth());
    const float height = static_cast<float>(scene.viewportHeight());
    const PhVector2f lo = scene.viewportToWorld(0.0f, height);
    const PhVector2f hi = scene.viewportToWorld(width, 0.0f);
    region = PhRectf(lo, hi - lo);
  }
  if (region.isEmpty()) {
    result.error = "the region shows nothing";
    return result;
  }
  const auto [width, height] =
      sizeFor(region.width() / region.height(), request.size);
  renderer.setSize(width, height);
  {
    std::lock_guard lock(PhSceneRuntime::gpuRenderMutex());
    if (renderer.renderRegion(scene, region, request.overlays))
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
  if (auto *sceneComposite = dynamic_cast<PhSceneComposite *>(&scene))
    return capture2d(*sceneComposite, request);
  if (auto *scene2d = dynamic_cast<PhScene2d *>(&scene))
    return captureScene2d(*scene2d, request);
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
      .meta(PhMeta::Unit, "deg")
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
      .meta(PhMeta::Unit, "deg")
      .property("aspect", &PhSceneCaptureResult::aspect)
      .property("lensShift", &PhSceneCaptureResult::lensShift)
      .property("region", &PhSceneCaptureResult::region)
      .property("canvas", &PhSceneCaptureResult::canvas);
}
