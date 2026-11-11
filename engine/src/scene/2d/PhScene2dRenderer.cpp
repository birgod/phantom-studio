#include "PhScene2dRenderer.hpp"
#include "PhCameraComponent2d.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhNode2d.hpp"
#include "PhPrimitiveBatch.hpp"
#include "PhScene2d.hpp"

namespace {
std::unique_ptr<PhGpuTexture> newTarget(PhGpuDevice &device, int width,
                                        int height, PhGpuSampleCount samples) {
  auto texture = device.newTexture();
  if (!texture)
    return nullptr;
  texture->setType(PhGpuTextureType::Texture2D);
  texture->setFormat(PhGpuTextureFormat::RGBA8);
  texture->setUsage(PhGpuTextureUsage::ColorTarget);
  texture->setSize(width, height);
  texture->setMipLevels(1);
  texture->setSampleCount(samples);
  if (!texture->create())
    return nullptr;
  return texture;
}
} // namespace

struct PhScene2dRenderer::Impl {
  std::unique_ptr<PhGpuTexture> renderTarget;
  std::unique_ptr<PhGpuTexture> msaaTarget; // null when MSAA is off
  PhGpuSampleCount samples = PhGpuSampleCount::Count1;
  PhImage cpuImage;
  int width = 0;
  int height = 0;
  PhColor clearColor{0.15f, 0.15f, 0.15f, 1.0f};
  bool pipelinedReadback = false;
  PhGpuTexture *sharedTarget = nullptr;
  PhPrimitiveBatch gizmos;

  // One pass: clear, the scene, then (for the editor) its gizmos; then the
  // picture leaves by the shared texture or a read-back.
  bool render(PhScene2d &scene, const PhMatrix4f &viewProjection,
              const PhColor &clear, bool editor,
              std::span<PhNode2d *const> selected) {
    if (!renderTarget || !renderTarget->isValid() || !cpuImage.isValid())
      return false;
    auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
    if (!gs || !gs->getDevice())
      return false;
    auto cb = gs->getDevice()->acquireCommandBuffer();
    if (!cb || !cb->isValid())
      return false;

    PhGpuColorTargetInfo color;
    if (msaaTarget) {
      color.texture = msaaTarget.get();
      color.resolveTexture = renderTarget.get();
    } else {
      color.texture = renderTarget.get();
    }
    color.clearColor = clear;
    color.clear = true;
    color.store = true;
    if (!cb->beginRenderPass(&color, 1, nullptr))
      return false;
    cb->setViewport(
        {0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)});
    cb->setScissor({0, 0, width, height});

    scene.draw(*cb, viewProjection, PhGpuTextureFormat::RGBA8, samples, editor);

    if (editor) {
      gizmos.setDepthFormat(PhGpuTextureFormat::Unknown);
      gizmos.setSampleCount(samples);
      gizmos.clear();
      scene.drawGizmos(gizmos, viewProjection, 1.0f / scene.getViewScale(),
                       selected);
      gizmos.flush(*cb, viewProjection, static_cast<float>(width),
                   static_cast<float>(height));
    }
    cb->endRenderPass();

    if (sharedTarget)
      return sharedTarget->copyFrom(*cb, *renderTarget);
    return renderTarget->download(*cb, cpuImage.data(), pipelinedReadback);
  }
};

PhScene2dRenderer::PhScene2dRenderer() : _impl(std::make_unique<Impl>()) {}
PhScene2dRenderer::~PhScene2dRenderer() = default;

void PhScene2dRenderer::setSize(int width, int height) {
  if (_impl->width == width && _impl->height == height && _impl->renderTarget)
    return;
  _impl->renderTarget.reset();
  _impl->msaaTarget.reset();
  _impl->cpuImage.clear();
  _impl->width = 0;
  _impl->height = 0;
  if (width <= 0 || height <= 0)
    return;
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;
  auto target =
      newTarget(*gs->getDevice(), width, height, PhGpuSampleCount::Count1);
  if (!target)
    return;
  const PhGpuSampleCount samples = gs->getMsaaSampleCount();
  std::unique_ptr<PhGpuTexture> msaa;
  if (samples != PhGpuSampleCount::Count1) {
    msaa = newTarget(*gs->getDevice(), width, height, samples);
    if (!msaa)
      return;
  }
  _impl->renderTarget = std::move(target);
  _impl->msaaTarget = std::move(msaa);
  _impl->samples = samples;
  _impl->cpuImage.resize(width, height, PhImage::Format::RGBA8);
  _impl->width = width;
  _impl->height = height;
}

int PhScene2dRenderer::width() const { return _impl->width; }
int PhScene2dRenderer::height() const { return _impl->height; }

bool PhScene2dRenderer::isReady() const {
  return _impl->renderTarget && _impl->renderTarget->isValid() &&
         _impl->cpuImage.isValid();
}

void PhScene2dRenderer::setClearColor(const PhColor &color) {
  _impl->clearColor = color;
}

void PhScene2dRenderer::setPipelinedReadback(bool on) {
  _impl->pipelinedReadback = on;
}

bool PhScene2dRenderer::collectReadback() {
  return _impl->renderTarget && _impl->renderTarget->collectPendingDownload();
}

bool PhScene2dRenderer::readbackSkipped() const {
  return _impl->renderTarget && _impl->renderTarget->lastDownloadSkipped();
}

bool PhScene2dRenderer::hasPendingReadback() const {
  return _impl->renderTarget && _impl->renderTarget->hasPendingDownload();
}

void PhScene2dRenderer::setSharedTarget(PhGpuTexture *target) {
  _impl->sharedTarget = target;
}

bool PhScene2dRenderer::render(PhScene2d &scene, PhCameraComponent2d &camera) {
  return _impl->render(scene, camera.getViewProjectionMatrix(),
                       camera.getBackgroundColor(), false, {});
}

bool PhScene2dRenderer::renderEditor(PhScene2d &scene,
                                     std::span<PhNode2d *const> selected) {
  scene.setViewportSize(_impl->width, _impl->height);
  return _impl->render(scene, scene.editorViewProjection(), _impl->clearColor,
                       true, selected);
}

const PhImage *PhScene2dRenderer::image() const {
  return _impl->cpuImage.isValid() ? &_impl->cpuImage : nullptr;
}
