#include "scene/3d/PhScene3dRenderer.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhLensWarp.hpp"
#include "render/PhPostProcessChain.hpp"
#include "scene/3d/PhOutlineRenderer.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhPanoramicCameraComponent3d.hpp"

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

// The pass that turns the depth buffer into metres (depth_metres.frag.hlsl).
// Cached for the whole process, as it has no per-renderer state; dropped at
// device teardown, since the cache outlives the device it belongs to.
struct MetresCache {
  std::unique_ptr<PhGpuShader> shader;
  std::unique_ptr<PhGpuPipeline> pipeline;
  std::unique_ptr<PhGpuSampler> sampler;
  PhGpuServer *teardownServer = nullptr;
};

MetresCache &metresCache() {
  static MetresCache cache;
  return cache;
}

MetresCache *ensureMetres() {
  auto &cache = metresCache();
  if (cache.pipeline && cache.pipeline->isValid())
    return &cache;

  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return nullptr;
  auto *device = gs->getDevice();
  if (cache.teardownServer != gs) {
    cache.teardownServer = gs;
    gs->addDeviceTeardownHandler([] {
      auto &cache = metresCache();
      cache.pipeline.reset();
      cache.shader.reset();
      cache.sampler.reset();
      cache.teardownServer = nullptr;
    });
  }

  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/fullscreen.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(
          "exe://shader/depth_metres.frag.spv")) {
    PH_LOG_ERROR("PhScene3dRenderer: failed to load the depth shaders");
    return nullptr;
  }
  shader->setVertexUniformBufferCount(0);
  shader->setFragmentSamplerCount(1);
  shader->setFragmentUniformBufferCount(1);
  if (!shader->create() || !shader->isValid())
    return nullptr;

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentFormats = {PhGpuTextureFormat::R32F};
  desc.sampleCount = PhGpuSampleCount::Count1;
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;
  auto pipeline = device->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("PhScene3dRenderer: depth pipeline create failed");
    return nullptr;
  }

  // Nearest: one depth texel to one output texel, never a blend of a near
  // surface and the one behind it.
  auto sampler = device->newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Nearest);
  sampler->setMagFilter(PhGpuSamplerFilter::Nearest);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!sampler->create())
    return nullptr;

  cache.shader = std::move(shader);
  cache.pipeline = std::move(pipeline);
  cache.sampler = std::move(sampler);
  return &cache;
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
  PhColor clearColor{0.0f, 0.0f, 0.0f, 1.0f};
  PhOutlineRenderer outline;
  PhPostProcessChain postProcess;
  std::unique_ptr<PhLensWarp> lensWarp;
  PhShadingMode shadingMode = PhShadingMode::Full;
  bool pipelinedReadback = false;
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
    MetresCache *cache = ensureMetres();
    if (!cache)
      return false;
    if (!metresTarget || int(metresTarget->width()) != width ||
        int(metresTarget->height()) != height) {
      auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
      auto target =
          gs && gs->getDevice() ? gs->getDevice()->newTexture() : nullptr;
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

    PhGpuColorTargetInfo target{};
    target.texture = metresTarget.get();
    target.clear = true;
    target.store = true;
    if (!commandBuffer.beginRenderPass(&target, 1))
      return false;
    commandBuffer.bindGraphicsPipeline(*cache->pipeline);
    commandBuffer.bindFragmentSampler(0, *depthTarget, *cache->sampler);
    const float depthToView[4] = {projection(2, 2), projection(2, 3),
                                  projection(3, 2), projection(3, 3)};
    commandBuffer.pushFragmentUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(depthToView),
                       sizeof(depthToView)));
    commandBuffer.draw(3);
    commandBuffer.endRenderPass();
    return true;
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
      auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
      auto depthBuffer = gs && gs->getDevice()
                             ? gs->getDevice()->acquireCommandBuffer()
                             : nullptr;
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

void PhScene3dRenderer::setSize(int width, int height) {
  if (_impl->width == width && _impl->height == height && _impl->sceneTarget) {
    return;
  }

  _impl->sceneTarget.reset();
  _impl->displayTarget.reset();
  _impl->depthTarget.reset();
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

  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice()) {
    return;
  }

  // Everything here is single-sampled. The post chain's FXAA does the
  // anti-aliasing instead of MSAA, so the depth buffer survives into the
  // overlay pass -- an MSAA depth buffer cannot be attached to the
  // single-sampled pass that draws over the tone-mapped image.
  auto sceneTarget = newSceneTarget(*gs->getDevice(), width, height,
                                    toLinear(_impl->clearColor));
  if (!sceneTarget) {
    return;
  }

  auto displayTarget = gs->getDevice()->newTexture();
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

  auto depthTarget = gs->getDevice()->newTexture();
  if (!depthTarget) {
    return;
  }
  depthTarget->setType(PhGpuTextureType::Texture2D);
  depthTarget->setFormat(PhGpuTextureFormat::D32F);
  // Sampler as well: eye-dome lighting reads it in the tone-map pass.
  depthTarget->setUsage(PhGpuTextureUsage::DepthStencilTarget |
                        PhGpuTextureUsage::Sampler);
  depthTarget->setSize(width, height);
  depthTarget->setMipLevels(1);

  if (!depthTarget->create()) {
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
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;
  if (auto target =
          newSceneTarget(*gs->getDevice(), _impl->width, _impl->height, linear))
    _impl->sceneTarget = std::move(target);
}

void PhScene3dRenderer::setShadingMode(PhShadingMode mode) {
  _impl->shadingMode = mode;
}

PhShadingMode PhScene3dRenderer::getShadingMode() const {
  return _impl->shadingMode;
}

bool PhScene3dRenderer::render(PhScene3d &scene) {
  return renderImpl(scene, scene.getRuntimeCamera(), nullptr);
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

  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;

  auto commandBuffer = gs->getDevice()->acquireCommandBuffer();
  if (!commandBuffer || !commandBuffer->isValid())
    return false;

  scene.prepareLightMaps(*commandBuffer, PhScene3dRenderMode::Runtime);
  scene.prepareEnvironment(*commandBuffer, PhScene3dRenderMode::Runtime);
  if (const auto *environment = scene.getFrameEnvironment()) {
    _impl->postProcess.setToneMapping(environment->toneMapping);
    _impl->postProcess.setExposure(environment->exposure);
  }

  if (!scene.renderPanoramicView(*commandBuffer, camera, *_impl->sceneTarget))
    return false;

  if (!_impl->postProcess.render(*commandBuffer, *_impl->sceneTarget,
                                 *_impl->displayTarget))
    return false;

  return _impl->finish(*commandBuffer);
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

  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice()) {
    return false;
  }

  auto commandBuffer = gs->getDevice()->acquireCommandBuffer();
  if (!commandBuffer || !commandBuffer->isValid()) {
    return false;
  }

  // Depth maps -- the lights' shadows and the projectors' occlusion, one atlas
  // -- and the environment both have to be complete before the scene pass
  // samples them, and both open passes of their own.
  scene.prepareLightMaps(*commandBuffer, selectedNodes
                                             ? PhScene3dRenderMode::Editor
                                             : PhScene3dRenderMode::Runtime);

  // Convolve the environment before anything reads it, and before any pass is
  // open -- the prefilter needs passes of its own.
  scene.prepareEnvironment(*commandBuffer, selectedNodes
                                               ? PhScene3dRenderMode::Editor
                                               : PhScene3dRenderMode::Runtime);

  // The scene says how it is graded; a view applies it. Set before the scene
  // pass so the same frame is what gets tone mapped, and left alone when the
  // scene has no environment so a caller's own choice still stands.
  if (const auto *environment = scene.getFrameEnvironment()) {
    _impl->postProcess.setToneMapping(environment->toneMapping);
    _impl->postProcess.setExposure(environment->exposure);
  }

  // Render cameras with a target texture before the viewport pass.
  // Target textures see the same maps: they are a property of the scene and
  // the viewpoints in it, not of the camera reading them.
  // Once per step: a second view of the same step (a camera preview beside the
  // main view, an output) would only draw the same pictures again.
  if (scene.claimOffscreenFrame()) {
    scene.renderTargetTextures(*commandBuffer);
    scene.renderCameraFeeds(*commandBuffer);
    // Panoramas last among the offscreen work: each is six full scene passes,
    // and they read the same maps and environment everything else does.
    scene.renderPanoramicCameras(*commandBuffer);
  }

  // Selection outline: rasterize selected silhouettes into the mask before the
  // viewport pass; composited after it (below).
  bool outline = false;
  if (selectedNodes && !selectedNodes->empty())
    outline = _impl->outline.renderMask(*commandBuffer, *selectedNodes,
                                        camera->getViewProjectionMatrix());

  const PhScene3dRenderMode mode = selectedNodes ? PhScene3dRenderMode::Editor
                                                 : PhScene3dRenderMode::Runtime;
  const auto viewportWidth = static_cast<uint32_t>(_impl->width);
  const auto viewportHeight = static_cast<uint32_t>(_impl->height);

  // A view of what the camera would really record comes through its lens. The
  // editor's own view is for working in, and its gizmos are drawn straight.
  PhLensWarp *warp = nullptr;
  if (!selectedNodes && camera->bendsPicture()) {
    if (!_impl->lensWarp)
      _impl->lensWarp = std::make_unique<PhLensWarp>();
    if (_impl->lensWarp->prepare(
            *commandBuffer,
            camera->getIntrinsics().filling(_impl->width, _impl->height),
            PhGpuSampleCount::Count1))
      warp = _impl->lensWarp.get();
  } else {
    _impl->lensWarp.reset();
  }

  // Pass 1: lit geometry, in linear HDR.
  PhGpuColorTargetInfo colorTarget;
  colorTarget.texture = warp ? warp->sceneTarget() : _impl->sceneTarget.get();
  colorTarget.clearColor = toLinear(_impl->clearColor);
  colorTarget.clear = true;
  colorTarget.store = true;

  PhGpuDepthStencilTargetInfo depthInfo;
  depthInfo.texture = warp ? warp->depthTarget() : _impl->depthTarget.get();
  depthInfo.clearDepth = 1.0f;
  depthInfo.clearDepthEnabled = true;
  // The overlay pass reads it back.
  depthInfo.storeDepth = !warp;

  if (!commandBuffer->beginRenderPass(&colorTarget, 1, &depthInfo)) {
    return false;
  }
  if (warp)
    scene.renderScene(*commandBuffer, *camera, mode,
                      static_cast<uint32_t>(warp->width()),
                      static_cast<uint32_t>(warp->height()), _impl->shadingMode,
                      &warp->overscan());
  else
    scene.renderScene(*commandBuffer, *camera, mode, viewportWidth,
                      viewportHeight, _impl->shadingMode);
  commandBuffer->endRenderPass();
  if (warp && !warp->render(*commandBuffer, *_impl->sceneTarget))
    return false;

  // Exposure, tone mapping and FXAA, once, into the display image. Eye-dome
  // lighting when something drawn asked for it; through a lens the depth is
  // the straight one, which does not line up with the picture.
  const PhRender3dRequests &requests = scene.getFrameRequests();
  _impl->postProcess.setEyeDome(warp ? 0.0f : requests.eyeDome,
                                requests.eyeDomeRadius);
  PhPostProcessChain::Depth depth;
  depth.texture = _impl->depthTarget.get();
  depth.projection = camera->getProjectionMatrix();
  if (!_impl->postProcess.render(*commandBuffer, *_impl->sceneTarget,
                                 *_impl->displayTarget,
                                 warp ? nullptr : &depth)) {
    return false;
  }
  // What a depth camera would measure, while the depth is still there.
  if (_impl->depthReadback && !warp && !selectedNodes)
    _impl->depthDrawn = _impl->drawMetres(*commandBuffer, depth.projection);

  // Pass 2: the grid, gizmos and other overlays, in display colour, still
  // depth-tested against the geometry from pass 1.
  PhGpuColorTargetInfo overlayTarget;
  overlayTarget.texture = _impl->displayTarget.get();
  overlayTarget.clear = false;
  overlayTarget.store = true;

  PhGpuDepthStencilTargetInfo overlayDepth;
  overlayDepth.texture = _impl->depthTarget.get();
  overlayDepth.clearDepthEnabled = false;
  overlayDepth.storeDepth = false;

  // Its depth is the straight one in the warp, so nothing to test against here.
  if (!warp &&
      commandBuffer->beginRenderPass(&overlayTarget, 1, &overlayDepth)) {
    scene.renderOverlay(
        *commandBuffer, *camera, mode, viewportWidth, viewportHeight,
        selectedNodes ? std::span<PhNode3d *const>(*selectedNodes)
                      : std::span<PhNode3d *const>());
    commandBuffer->endRenderPass();
  }

  if (outline)
    _impl->outline.composite(*commandBuffer, *_impl->displayTarget);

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
