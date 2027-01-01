#include "scene/3d/PhScene3dRenderer.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhLensWarp.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhSceneDepth.hpp"
#include "render/PhStereoPicture.hpp"
#include "render/PhUvPicture.hpp"
#include "scene/3d/PhOutlineRenderer.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhPanoramicCameraComponent3d.hpp"
#include "scene/3d/components/PhUvCameraComponent3d.hpp"

#include <algorithm>
#include <cmath>

namespace {

// The clear colour is picked in display space -- it is a background somebody
// chose by eye -- but the scene target is linear. Decoding it here with the
// same 2.2 the chain re-encodes with means the background arrives on screen as
// picked, exactly as an unlit surface does. Premultiplied, as everything in the
// scene target is: the scene blends over it premultiplied, and the chain
// divides the alpha back out (tonemap.frag.hlsl).
PhColor toLinear(const PhColor &c) {
  return PhColor(std::pow(c.r, 2.2f) * c.a, std::pow(c.g, 2.2f) * c.a,
                 std::pow(c.b, 2.2f) * c.a, c.a);
}

// Behind a view for working in that does not show the scene's light: grey edges
// and grey shapes are to stand out from it.
const PhColor kStudioColor(0.2f, 0.21f, 0.23f, 1.0f);

// Linear HDR, what the scene draws into and clears to `clearColor`.
std::unique_ptr<PhGpuTexture> newSceneTarget(PhGpuDevice &device, int width,
                                             int height,
                                             const PhColor &clearColor) {
  auto target = device.newTexture();
  if (!target)
    return nullptr;
  target->setType(PhGpuTextureType::Texture2D);
  target->setFormat(PhPostProcessChain::HdrFormat);
  // Sampler as well as ColorTarget: the tone-map pass reads it back.
  target->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
  target->setSize(width, height);
  target->setMipLevels(1);
  target->setClearColor(clearColor);
  if (!target->create())
    return nullptr;
  return target;
}

std::unique_ptr<PhGpuTexture> newDepthTarget(PhGpuDevice &device, int width,
                                             int height) {
  auto target = device.newTexture();
  if (!target)
    return nullptr;
  target->setType(PhGpuTextureType::Texture2D);
  target->setFormat(PhGpuTextureFormat::D32F);
  // Sampler as well: eye-dome lighting reads it in the tone-map pass.
  target->setUsage(PhGpuTextureUsage::DepthStencilTarget |
                   PhGpuTextureUsage::Sampler);
  target->setSize(width, height);
  target->setMipLevels(1);
  if (!target->create())
    return nullptr;
  return target;
}

} // namespace

struct PhScene3dRenderer::Impl {
  // Linear HDR, what the scene draws into.
  std::unique_ptr<PhGpuTexture> sceneTarget;
  // Display image: the post chain writes it, overlays draw on top of it, and
  // it is what gets read back.
  std::unique_ptr<PhGpuTexture> displayTarget;
  std::unique_ptr<PhGpuTexture> depthTarget;
  PhImage cpuImage;
  int width = 0;
  int height = 0;
  float pixelRatio = 1.0f;
  PhColor clearColor{0.0f, 0.0f, 0.0f, 1.0f};
  PhOutlineRenderer outline;
  PhPostProcessChain postProcess;
  std::unique_ptr<PhLensWarp> lensWarp;
  std::unique_ptr<PhStereoPicture> stereo;
  std::unique_ptr<PhUvPicture> uv;
  PhShadingMode shadingMode = PhShadingMode::Full;
  bool pipelinedReadback = false;
  bool standsAlone = false;
  float coarseness = 1.0f;
  float resolution = 1.0f;
  // In place of sceneTarget and depthTarget when there are fewer pixels; kept,
  // for a view goes back and forth.
  std::unique_ptr<PhGpuTexture> fewerScene, fewerDepth;

  bool ensureFewer() {
    const auto across = [&](int pixels) {
      return std::max(static_cast<int>(std::lround(pixels * resolution)), 1);
    };
    const int wide = across(width), high = across(height);
    const PhColor background = toLinear(clearColor);
    if (fewerScene && fewerDepth && int(fewerScene->width()) == wide &&
        int(fewerScene->height()) == high &&
        fewerScene->clearColor() == background)
      return true;
    fewerScene.reset();
    fewerDepth.reset();
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!gs || !gs->device())
      return false;
    fewerScene = newSceneTarget(*gs->device(), wide, high, background);
    fewerDepth = newDepthTarget(*gs->device(), wide, high);
    return fewerScene && fewerDepth;
  }

  // Where the picture goes instead of being read back (setSharedTarget).
  PhGpuTexture *sharedTarget = nullptr;
  // Depth read back as metres (setDepthReadback): drawn into metresTarget
  // this frame, then read into cpuDepth.
  bool depthReadback = false;
  bool depthDrawn = false;
  bool depthValid = false;
  std::unique_ptr<PhGpuTexture> metresTarget;
  PhImage cpuDepth;

  // The depth buffer as metres along the view, into metresTarget. Before the
  // overlay pass, which does not keep the depth.
  bool drawMetres(PhGpuCommandBuffer &commandBuffer,
                  const PhMatrix4f &projection) {
    if (!metresTarget || int(metresTarget->width()) != width ||
        int(metresTarget->height()) != height) {
      auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
      auto target = gs && gs->device() ? gs->device()->newTexture() : nullptr;
      if (!target)
        return false;
      target->setType(PhGpuTextureType::Texture2D);
      target->setFormat(PhGpuTextureFormat::R32F);
      target->setUsage(PhGpuTextureUsage::ColorTarget);
      target->setSize(width, height);
      target->setMipLevels(1);
      if (!target->create())
        return false;
      metresTarget = std::move(target);
      cpuDepth.resize(width, height, PhImage::Format::R32F);
    }

    // In the camera's own space, where the eye is the origin.
    return phDrawDepthMetres(commandBuffer, *depthTarget, *metresTarget,
                             projection, PhVector3f(0.0f, 0.0f, 0.0f));
  }

  // The frame is drawn: hand it to whoever shares it, or read it back. The
  // depth after it, on a command buffer of its own (a download submits).
  bool finish(PhGpuCommandBuffer &commandBuffer) {
    const bool done =
        sharedTarget ? sharedTarget->copyFrom(commandBuffer, *displayTarget)
                     : displayTarget->download(commandBuffer, cpuImage.data(),
                                               pipelinedReadback);
    if (depthDrawn) {
      depthDrawn = false;
      auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
      auto depthBuffer =
          gs && gs->device() ? gs->device()->acquireCommandBuffer() : nullptr;
      depthValid = depthBuffer && depthBuffer->isValid() &&
                   metresTarget->download(*depthBuffer, cpuDepth.data(), false);
    }
    return done;
  }
};

PhScene3dRenderer::PhScene3dRenderer() : _impl(std::make_unique<Impl>()) {}

PhScene3dRenderer::~PhScene3dRenderer() = default;

void PhScene3dRenderer::setPipelinedReadback(bool on) {
  _impl->pipelinedReadback = on;
}

void PhScene3dRenderer::setDepthReadback(bool on) {
  _impl->depthReadback = on;
  if (!on) {
    _impl->metresTarget.reset();
    _impl->cpuDepth.clear();
    _impl->depthValid = false;
  }
}

const PhImage *PhScene3dRenderer::depthImage() const {
  return _impl->depthValid && _impl->cpuDepth.isValid() ? &_impl->cpuDepth
                                                        : nullptr;
}

void PhScene3dRenderer::setSharedTarget(PhGpuTexture *target) {
  _impl->sharedTarget = target;
}

void PhScene3dRenderer::setSize(int width, int height, float pixelRatio) {
  _impl->pixelRatio = pixelRatio > 0.0f ? pixelRatio : 1.0f;
  if (_impl->width == width && _impl->height == height && _impl->sceneTarget) {
    return;
  }

  _impl->sceneTarget.reset();
  _impl->displayTarget.reset();
  _impl->depthTarget.reset();
  _impl->fewerScene.reset();
  _impl->fewerDepth.reset();
  _impl->metresTarget.reset();
  _impl->cpuImage.clear();
  _impl->cpuDepth.clear();
  _impl->depthValid = false;
  _impl->width = 0;
  _impl->height = 0;

  if (width <= 0 || height <= 0) {
    _impl->outline.setSize(0, 0);
    _impl->postProcess.setSize(0, 0);
    return;
  }

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device()) {
    return;
  }

  // Everything here is single-sampled. The post chain's FXAA does the
  // anti-aliasing instead of MSAA, so the depth buffer survives into the
  // overlay pass -- an MSAA depth buffer cannot be attached to the
  // single-sampled pass that draws over the tone-mapped image.
  auto sceneTarget =
      newSceneTarget(*gs->device(), width, height, toLinear(_impl->clearColor));
  if (!sceneTarget) {
    return;
  }

  auto displayTarget = gs->device()->newTexture();
  if (!displayTarget) {
    return;
  }
  displayTarget->setType(PhGpuTextureType::Texture2D);
  displayTarget->setFormat(PhGpuTextureFormat::RGBA8);
  displayTarget->setUsage(PhGpuTextureUsage::ColorTarget);
  displayTarget->setSize(width, height);
  displayTarget->setMipLevels(1);
  if (!displayTarget->create()) {
    return;
  }

  auto depthTarget = newDepthTarget(*gs->device(), width, height);
  if (!depthTarget) {
    return;
  }

  _impl->sceneTarget = std::move(sceneTarget);
  _impl->displayTarget = std::move(displayTarget);
  _impl->depthTarget = std::move(depthTarget);
  _impl->cpuImage.resize(width, height, PhImage::Format::RGBA8);
  _impl->width = width;
  _impl->height = height;
  _impl->outline.setSize(width, height);
  _impl->postProcess.setSize(width, height);
}

PhPostProcessChain &PhScene3dRenderer::postProcess() {
  return _impl->postProcess;
}

int PhScene3dRenderer::width() const { return _impl->width; }

int PhScene3dRenderer::height() const { return _impl->height; }

bool PhScene3dRenderer::isReady() const {
  return _impl->sceneTarget && _impl->sceneTarget->isValid() &&
         _impl->displayTarget && _impl->displayTarget->isValid() &&
         _impl->depthTarget && _impl->depthTarget->isValid() &&
         _impl->cpuImage.isValid();
}

void PhScene3dRenderer::setClearColor(const PhColor &color) {
  _impl->clearColor = color;

  // The scene target is built for the colour it is cleared to; a new one only
  // takes a new target, not the rest of the frame's.
  const PhColor linear = toLinear(color);
  if (!_impl->sceneTarget || _impl->sceneTarget->clearColor() == linear)
    return;
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return;
  if (auto target =
          newSceneTarget(*gs->device(), _impl->width, _impl->height, linear))
    _impl->sceneTarget = std::move(target);
}

void PhScene3dRenderer::setShadingMode(PhShadingMode mode) {
  _impl->shadingMode = mode;
}

PhShadingMode PhScene3dRenderer::shadingMode() const {
  return _impl->shadingMode;
}

void PhScene3dRenderer::setStandsAlone(bool on) { _impl->standsAlone = on; }

void PhScene3dRenderer::setDetail(float coarseness, float resolution) {
  _impl->coarseness = coarseness;
  _impl->resolution = std::clamp(resolution, 0.0f, 1.0f);
}

bool PhScene3dRenderer::render(PhScene3d &scene) {
  return renderImpl(scene, scene.runtimeCamera(), nullptr);
}

bool PhScene3dRenderer::render(PhScene3d &scene, PhCameraComponent3d &camera) {
  return renderImpl(scene, &camera, nullptr);
}

// The panorama's own path. It shares the tail of renderImpl -- prepare the
// maps and the environment, grade, read back -- but not its middle: there is no
// view-projection to draw a scene pass with, and no overlay pass either, since
// the grid and the gizmos are drawn in screen space for a frustum that does not
// exist here.
bool PhScene3dRenderer::render(PhScene3d &scene,
                               PhPanoramicCameraComponent3d &camera) {
  _impl->depthValid = false;
  _impl->depthDrawn = false;
  if (!isReady())
    return false;

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;

  auto commandBuffer = gs->device()->acquireCommandBuffer();
  if (!commandBuffer || !commandBuffer->isValid())
    return false;

  scene.prepareLightMaps(*commandBuffer, PhScene3dRenderMode::Runtime);
  scene.prepareEnvironment(*commandBuffer, PhScene3dRenderMode::Runtime);
  if (camera.stereoLayout() != PhStereoLayout::None) {
    if (!_impl->stereo)
      _impl->stereo = std::make_unique<PhStereoPicture>();
    return scene.renderPanoramicStereo(*commandBuffer, camera, *_impl->stereo,
                                       _impl->postProcess,
                                       *_impl->displayTarget) &&
           _impl->finish(*commandBuffer);
  }
  _impl->stereo.reset();
  scene.gradeView(_impl->postProcess, &camera);

  if (!scene.renderPanoramicView(*commandBuffer, camera, *_impl->sceneTarget))
    return false;

  if (!_impl->postProcess.render(*commandBuffer, *_impl->sceneTarget,
                                 *_impl->displayTarget))
    return false;

  return _impl->finish(*commandBuffer);
}

bool PhScene3dRenderer::render(PhScene3d &scene,
                               PhUvCameraComponent3d &camera) {
  _impl->depthValid = false;
  _impl->depthDrawn = false;
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!isReady() || !gs || !gs->device())
    return false;
  auto commandBuffer = gs->device()->acquireCommandBuffer();
  if (!commandBuffer || !commandBuffer->isValid())
    return false;

  scene.prepareLightMaps(*commandBuffer, PhScene3dRenderMode::Runtime);
  scene.prepareEnvironment(*commandBuffer, PhScene3dRenderMode::Runtime);
  if (!_impl->uv)
    _impl->uv = std::make_unique<PhUvPicture>();
  return scene.renderUvPicture(*commandBuffer, camera, *_impl->uv,
                               _impl->postProcess, _impl->clearColor,
                               *_impl->displayTarget) &&
         _impl->finish(*commandBuffer);
}

bool PhScene3dRenderer::renderEditor(
    PhScene3d &scene, PhCameraComponent3d &camera,
    const std::vector<PhNode3d *> &selectedNodes) {
  return renderImpl(scene, &camera, &selectedNodes);
}

bool PhScene3dRenderer::renderImpl(
    PhScene3d &scene, PhCameraComponent3d *camera,
    const std::vector<PhNode3d *> *selectedNodes) {
  _impl->depthValid = false;
  _impl->depthDrawn = false;
  if (!isReady()) {
    return false;
  }
  if (!camera) {
    return false;
  }

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device()) {
    return false;
  }

  auto commandBuffer = gs->device()->acquireCommandBuffer();
  if (!commandBuffer || !commandBuffer->isValid()) {
    return false;
  }

  const PhScene3dRenderMode mode = selectedNodes ? PhScene3dRenderMode::Editor
                                                 : PhScene3dRenderMode::Runtime;
  // The other modes do not show the scene's light, but the pictures that its
  // own cameras take do, and the decals of Simple are prepared with it.
  const bool isSceneLit = _impl->shadingMode == PhShadingMode::Full;
  const bool needsLight = isSceneLit || scene.hasOffscreenCameras();

  // Depth maps -- the lights' shadows and the projectors' occlusion, one atlas
  // -- and the environment both have to be complete before the scene pass
  // samples them, and both open passes of their own.
  if (needsLight ||
      (_impl->shadingMode == PhShadingMode::Simple && scene.hasDecals(mode)))
    scene.prepareLightMaps(*commandBuffer, mode);

  // Convolve the environment before anything reads it, and before any pass is
  // open -- the prefilter needs passes of its own.
  if (needsLight)
    scene.prepareEnvironment(*commandBuffer, mode);

  if (isSceneLit)
    scene.gradeView(_impl->postProcess);
  else
    _impl->postProcess.setEffects({});

  // Render cameras with a target texture before the viewport pass.
  // Target textures see the same maps: they are a property of the scene and
  // the viewpoints in it, not of the camera reading them.
  // Once per step: a second view of the same step (a camera preview beside the
  // main view, an output) would only draw the same pictures again.
  if (scene.claimOffscreenFrame()) {
    scene.renderUvCameras(*commandBuffer);
    scene.renderTargetTextures(*commandBuffer);
    scene.renderCameraFeeds(*commandBuffer);
    // Panoramas last among the offscreen work: each is six full scene passes,
    // and they read the same maps and environment everything else does.
    scene.renderPanoramicCameras(*commandBuffer);
  }

  // What both of its eyes see. A depth camera has one, and the editor's own
  // view is for working in.
  if (!selectedNodes && camera->stereoLayout() != PhStereoLayout::None &&
      _impl->shadingMode == PhShadingMode::Full && !_impl->depthReadback) {
    if (!_impl->stereo)
      _impl->stereo = std::make_unique<PhStereoPicture>();
    return scene.renderStereo(*commandBuffer, *camera, *_impl->stereo,
                              _impl->postProcess, _impl->clearColor,
                              *_impl->displayTarget, _impl->standsAlone) &&
           _impl->finish(*commandBuffer);
  }
  _impl->stereo.reset();

  const bool hasFewer = _impl->resolution < 1.0f && !_impl->depthReadback &&
                        (selectedNodes || !camera->bendsPicture()) &&
                        _impl->ensureFewer();
  const float resolution = hasFewer ? _impl->resolution : 1.0f;
  PhGpuTexture &sceneTarget =
      hasFewer ? *_impl->fewerScene : *_impl->sceneTarget;
  PhGpuTexture &depthTarget =
      hasFewer ? *_impl->fewerDepth : *_impl->depthTarget;

  // Selection outline: rasterize selected silhouettes into the mask before the
  // viewport pass; composited after it (below).
  bool outline = false;
  if (selectedNodes && !selectedNodes->empty())
    outline = _impl->outline.renderMask(*commandBuffer, *selectedNodes,
                                        camera->viewProjectionMatrix(),
                                        _impl->coarseness / resolution);

  // A view of what the camera would really record comes through its lens. The
  // editor's own view is for working in, and its gizmos are drawn straight.
  PhLensWarp *warp = nullptr;
  if (!selectedNodes && camera->bendsPicture()) {
    if (!_impl->lensWarp)
      _impl->lensWarp = std::make_unique<PhLensWarp>();
    if (_impl->lensWarp->prepare(
            *commandBuffer,
            camera->intrinsics().filling(_impl->width, _impl->height),
            PhGpuSampleCount::Count1))
      warp = _impl->lensWarp.get();
  } else {
    _impl->lensWarp.reset();
  }

  // Lit geometry, in linear HDR.
  PhScene3dTarget target;
  target.color = warp ? warp->sceneTarget() : &sceneTarget;
  target.depth = warp ? warp->depthTarget() : &depthTarget;
  // What the scene has behind it may be as bright as what stands before it
  // here.
  target.clearColor =
      toLinear(isSceneLit || !selectedNodes ? _impl->clearColor : kStudioColor);
  // The overlay pass reads it back.
  target.keepsDepth = !warp;
  target.coarseness = _impl->coarseness;
  target.resolution = resolution;
  if (!scene.renderScene(*commandBuffer, *camera, mode, target,
                         _impl->shadingMode, warp ? &warp->overscan() : nullptr,
                         _impl->standsAlone))
    return false;
  if (warp && !warp->render(*commandBuffer, *_impl->sceneTarget))
    return false;

  // Exposure, tone mapping and FXAA, once, into the display image. Eye-dome
  // lighting when something drawn asked for it; through a lens the depth is
  // the straight one, which does not line up with the picture.
  const PhRender3dRequests &requests = scene.frameRequests();
  _impl->postProcess.setEyeDome(warp ? 0.0f : requests.eyeDome,
                                requests.eyeDomeRadius);
  PhPostProcessChain::Depth depth;
  depth.texture = &depthTarget;
  depth.projection = camera->projectionMatrix();
  // Without the scene's light its grade has nothing to go by, and the colours
  // are to be those chosen.
  const PhToneMapping toneMapping = _impl->postProcess.toneMapping();
  const float exposure = _impl->postProcess.exposure();
  if (!isSceneLit) {
    _impl->postProcess.setToneMapping(PhToneMapping::None);
    _impl->postProcess.setExposure(1.0f);
  }
  const bool isGraded =
      _impl->postProcess.render(*commandBuffer, sceneTarget,
                                *_impl->displayTarget, warp ? nullptr : &depth);
  _impl->postProcess.setToneMapping(toneMapping);
  _impl->postProcess.setExposure(exposure);
  if (!isGraded)
    return false;
  // What a depth camera would measure, while the depth is still there.
  if (_impl->depthReadback && !warp && !selectedNodes)
    _impl->depthDrawn = _impl->drawMetres(*commandBuffer, depth.projection);

  // The grid, gizmos and other overlays, in display colour, still
  // depth-tested against the scene's geometry.
  PhGpuColorTargetInfo overlayTarget;
  overlayTarget.texture = _impl->displayTarget.get();
  overlayTarget.clear = false;
  overlayTarget.store = true;

  PhGpuDepthStencilTargetInfo overlayDepth;
  overlayDepth.texture = _impl->depthTarget.get();
  // With fewer pixels the scene is in another one.
  overlayDepth.clearDepthEnabled = hasFewer;
  overlayDepth.storeDepth = false;

  // Its depth is the straight one in the warp, so nothing to test against here.
  if (!warp &&
      commandBuffer->beginRenderPass(&overlayTarget, 1, &overlayDepth)) {
    const auto width = static_cast<float>(_impl->width);
    const auto height = static_cast<float>(_impl->height);
    // What a primitive batch scales its widths by.
    commandBuffer->setViewport({0.0f, 0.0f, width, height});
    if (hasFewer)
      phStretchDepth(*commandBuffer, depthTarget);
    scene.renderOverlay(
        *commandBuffer, *camera, mode, width / _impl->pixelRatio,
        height / _impl->pixelRatio, _impl->pixelRatio,
        selectedNodes ? std::span<PhNode3d *const>(*selectedNodes)
                      : std::span<PhNode3d *const>());
    commandBuffer->endRenderPass();
  }

  if (outline)
    _impl->outline.composite(*commandBuffer, *_impl->displayTarget,
                             _impl->pixelRatio);

  return _impl->finish(*commandBuffer);
}

bool PhScene3dRenderer::collectReadback() {
  return _impl->displayTarget && _impl->displayTarget->collectPendingDownload();
}

bool PhScene3dRenderer::hasPendingReadback() const {
  return _impl->displayTarget && _impl->displayTarget->hasPendingDownload();
}

bool PhScene3dRenderer::readbackSkipped() const {
  return _impl->displayTarget && _impl->displayTarget->lastDownloadSkipped();
}

const PhImage *PhScene3dRenderer::image() const {
  return _impl->cpuImage.isValid() ? &_impl->cpuImage : nullptr;
}
