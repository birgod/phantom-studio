#include "PhScene2dRenderer.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuTexture.hpp"
#include "PhGraphicsServer.hpp"
#include "PhScene2d.hpp"

struct PhScene2dRenderer::Impl {
  std::unique_ptr<PhGpuTexture> renderTarget;
  PhImage cpuImage;
  int width = 0;
  int height = 0;
  PhColor clearColor{0.0f, 0.0f, 0.0f, 1.0f};
};

PhScene2dRenderer::PhScene2dRenderer() : _impl(std::make_unique<Impl>()) {}
PhScene2dRenderer::~PhScene2dRenderer() = default;

void PhScene2dRenderer::setSize(int width, int height) {
  if (_impl->width == width && _impl->height == height && _impl->renderTarget)
    return;

  _impl->renderTarget.reset();
  _impl->cpuImage.clear();
  _impl->width = 0;
  _impl->height = 0;

  if (width <= 0 || height <= 0)
    return;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGraphicsServer>();
  if (!gs || !gs->getDevice())
    return;

  auto rt = gs->getDevice()->newTexture();
  if (!rt)
    return;
  rt->setType(PhGpuTextureType::Texture2D);
  rt->setFormat(PhGpuTextureFormat::RGBA8);
  rt->setUsage(PhGpuTextureUsage::ColorTarget);
  rt->setSize(width, height);
  rt->setMipLevels(1);
  if (!rt->create())
    return;

  _impl->renderTarget = std::move(rt);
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

void PhScene2dRenderer::setClearColor(const PhColor &c) {
  _impl->clearColor = c;
}

bool PhScene2dRenderer::render(PhScene2d &scene) {
  if (!isReady())
    return false;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGraphicsServer>();
  if (!gs || !gs->getDevice())
    return false;

  auto commandBuffer = gs->getDevice()->acquireCommandBuffer();
  if (!commandBuffer || !commandBuffer->isValid())
    return false;

  PhGpuColorTargetInfo colorTarget;
  colorTarget.texture = _impl->renderTarget.get();
  colorTarget.clearColor = _impl->clearColor;
  colorTarget.clear = true;
  colorTarget.store = true;

  if (!commandBuffer->beginRenderPass(&colorTarget, 1, nullptr))
    return false;

  commandBuffer->setViewport({0.0f, 0.0f, static_cast<float>(_impl->width),
                              static_cast<float>(_impl->height)});
  scene.renderScene(*commandBuffer);
  commandBuffer->endRenderPass();

  if (!_impl->renderTarget->download(*commandBuffer, _impl->cpuImage.data()))
    return false;

  return true;
}

const PhImage *PhScene2dRenderer::image() const {
  return _impl->cpuImage.isValid() ? &_impl->cpuImage : nullptr;
}
