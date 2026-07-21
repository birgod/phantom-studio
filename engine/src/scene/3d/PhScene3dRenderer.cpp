#include "PhScene3dRenderer.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhOutlineRenderer.hpp"
#include "PhScene3d.hpp"

struct PhScene3dRenderer::Impl {
  std::unique_ptr<PhGpuTexture> renderTarget;
  std::unique_ptr<PhGpuTexture> msaaTarget; // null when MSAA is unsupported
  std::unique_ptr<PhGpuTexture> depthTarget;
  PhImage cpuImage;
  int width = 0;
  int height = 0;
  PhColor clearColor{0.0f, 0.0f, 0.0f, 1.0f};
  PhOutlineRenderer outline;
  bool pipelinedReadback = false;
};

PhScene3dRenderer::PhScene3dRenderer() : _impl(std::make_unique<Impl>()) {}

PhScene3dRenderer::~PhScene3dRenderer() = default;

void PhScene3dRenderer::setPipelinedReadback(bool on) {
  _impl->pipelinedReadback = on;
}

void PhScene3dRenderer::setSize(int width, int height) {
  if (_impl->width == width && _impl->height == height && _impl->renderTarget) {
    return;
  }

  _impl->renderTarget.reset();
  _impl->msaaTarget.reset();
  _impl->depthTarget.reset();
  _impl->cpuImage.clear();
  _impl->width = 0;
  _impl->height = 0;

  if (width <= 0 || height <= 0) {
    _impl->outline.setSize(0, 0);
    return;
  }

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice()) {
    return;
  }

  auto renderTarget = gs->getDevice()->newTexture();
  if (!renderTarget) {
    return;
  }

  renderTarget->setType(PhGpuTextureType::Texture2D);
  renderTarget->setFormat(PhGpuTextureFormat::RGBA8);
  renderTarget->setUsage(PhGpuTextureUsage::ColorTarget);
  renderTarget->setSize(width, height);
  renderTarget->setMipLevels(1);

  if (!renderTarget->create()) {
    return;
  }

  // MSAA target rendered into, then resolved to renderTarget.
  const PhGpuSampleCount sampleCount = gs->getMsaaSampleCount();
  std::unique_ptr<PhGpuTexture> msaaTarget;
  if (sampleCount != PhGpuSampleCount::Count1) {
    msaaTarget = gs->getDevice()->newTexture();
    if (!msaaTarget) {
      return;
    }
    msaaTarget->setType(PhGpuTextureType::Texture2D);
    msaaTarget->setFormat(PhGpuTextureFormat::RGBA8);
    msaaTarget->setUsage(PhGpuTextureUsage::ColorTarget);
    msaaTarget->setSize(width, height);
    msaaTarget->setMipLevels(1);
    msaaTarget->setSampleCount(sampleCount);

    if (!msaaTarget->create()) {
      return;
    }
  }

  auto depthTarget = gs->getDevice()->newTexture();
  if (!depthTarget) {
    return;
  }
  depthTarget->setType(PhGpuTextureType::Texture2D);
  depthTarget->setFormat(PhGpuTextureFormat::D32F);
  depthTarget->setUsage(PhGpuTextureUsage::DepthStencilTarget);
  depthTarget->setSize(width, height);
  depthTarget->setMipLevels(1);
  depthTarget->setSampleCount(sampleCount);

  if (!depthTarget->create()) {
    return;
  }

  _impl->renderTarget = std::move(renderTarget);
  _impl->msaaTarget = std::move(msaaTarget);
  _impl->depthTarget = std::move(depthTarget);
  _impl->cpuImage.resize(width, height, PhImage::Format::RGBA8);
  _impl->width = width;
  _impl->height = height;
  _impl->outline.setSize(width, height);
}

int PhScene3dRenderer::width() const { return _impl->width; }

int PhScene3dRenderer::height() const { return _impl->height; }

bool PhScene3dRenderer::isReady() const {
  return _impl->renderTarget && _impl->renderTarget->isValid() &&
         _impl->depthTarget && _impl->depthTarget->isValid() &&
         _impl->cpuImage.isValid();
}

void PhScene3dRenderer::setClearColor(const PhColor &color) {
  _impl->clearColor = color;
}

bool PhScene3dRenderer::render(PhScene3d &scene) {
  return renderImpl(scene, scene.getRuntimeCamera(), nullptr);
}

bool PhScene3dRenderer::renderEditor(
    PhScene3d &scene, PhCameraComponent3d &camera,
    const std::vector<PhNode3d *> &selectedNodes) {
  return renderImpl(scene, &camera, &selectedNodes);
}

bool PhScene3dRenderer::renderImpl(
    PhScene3d &scene, PhCameraComponent3d *camera,
    const std::vector<PhNode3d *> *selectedNodes) {
  if (!isReady()) {
    return false;
  }
  if (!camera) {
    return false;
  }

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice()) {
    return false;
  }

  auto commandBuffer = gs->getDevice()->acquireCommandBuffer();
  if (!commandBuffer || !commandBuffer->isValid()) {
    return false;
  }

  // Render cameras with a target texture before the viewport pass.
  scene.renderTargetTextures(*commandBuffer);
  scene.renderProjectorDepthMaps(*commandBuffer,
                                 selectedNodes ? PhScene3dRenderMode::Editor
                                               : PhScene3dRenderMode::Runtime);

  // Selection outline: rasterize selected silhouettes into the mask before the
  // viewport pass; composited after it (below).
  bool outline = false;
  if (selectedNodes && !selectedNodes->empty())
    outline = _impl->outline.renderMask(*commandBuffer, *selectedNodes,
                                        camera->getViewProjectionMatrix());

  PhGpuColorTargetInfo colorTarget;
  if (_impl->msaaTarget) {
    colorTarget.texture = _impl->msaaTarget.get();
    colorTarget.resolveTexture = _impl->renderTarget.get();
  } else {
    colorTarget.texture = _impl->renderTarget.get();
  }
  colorTarget.clearColor = _impl->clearColor;
  colorTarget.clear = true;
  colorTarget.store = true;

  PhGpuDepthStencilTargetInfo depthInfo;
  depthInfo.texture = _impl->depthTarget.get();
  depthInfo.clearDepth = 1.0f;
  depthInfo.clearDepthEnabled = true;
  depthInfo.storeDepth = false;

  if (!commandBuffer->beginRenderPass(&colorTarget, 1, &depthInfo)) {
    return false;
  }

  scene.renderScene(
      *commandBuffer, *camera,
      selectedNodes ? PhScene3dRenderMode::Editor
                    : PhScene3dRenderMode::Runtime,
      static_cast<uint32_t>(_impl->width), static_cast<uint32_t>(_impl->height),
      selectedNodes && !selectedNodes->empty() ? selectedNodes->front()
                                               : nullptr);
  commandBuffer->endRenderPass();

  if (outline)
    _impl->outline.composite(*commandBuffer, *_impl->renderTarget);

  if (!_impl->renderTarget->download(*commandBuffer, _impl->cpuImage.data(),
                                     _impl->pipelinedReadback)) {
    return false;
  }

  return true;
}

const PhImage *PhScene3dRenderer::image() const {
  return _impl->cpuImage.isValid() ? &_impl->cpuImage : nullptr;
}
