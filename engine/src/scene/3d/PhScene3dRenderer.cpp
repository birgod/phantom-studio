#include "PhScene3dRenderer.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuTexture.hpp"
#include "PhGraphicsServer.hpp"
#include "PhScene3d.hpp"
#include <iostream>
#include <vector>

struct PhScene3dRenderer::Impl {
  std::unique_ptr<PhGpuTexture> renderTarget;
  std::vector<uint8_t> cpuBuffer;
  int width = 0;
  int height = 0;
  PhColor clearColor{0.0f, 0.0f, 0.0f, 1.0f};
};

PhScene3dRenderer::PhScene3dRenderer() : _impl(std::make_unique<Impl>()) {}

PhScene3dRenderer::~PhScene3dRenderer() = default;

void PhScene3dRenderer::setSize(int width, int height) {
  if (_impl->width == width && _impl->height == height && _impl->renderTarget) {
    return;
  }

  _impl->renderTarget.reset();
  _impl->cpuBuffer.clear();
  _impl->width = 0;
  _impl->height = 0;

  if (width <= 0 || height <= 0) {
    return;
  }

  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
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
    std::cerr << "PhScene3dRenderer: failed to create render target ("
              << width << "x" << height << ")" << std::endl;
    return;
  }

  _impl->renderTarget = std::move(renderTarget);
  _impl->cpuBuffer.resize(static_cast<size_t>(width) * height * 4);
  _impl->width = width;
  _impl->height = height;
}

int PhScene3dRenderer::width() const { return _impl->width; }

int PhScene3dRenderer::height() const { return _impl->height; }

bool PhScene3dRenderer::isReady() const {
  return _impl->renderTarget && _impl->renderTarget->isValid() &&
         !_impl->cpuBuffer.empty();
}

void PhScene3dRenderer::setClearColor(const PhColor &color) {
  _impl->clearColor = color;
}

bool PhScene3dRenderer::render(PhScene3d &scene) {
  if (!isReady()) {
    return false;
  }

  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
  if (!gs || !gs->getDevice()) {
    return false;
  }

  auto commandBuffer = gs->getDevice()->acquireCommandBuffer();
  if (!commandBuffer || !commandBuffer->isValid()) {
    return false;
  }

  PhGpuColorTargetInfo colorTarget;
  colorTarget.texture = _impl->renderTarget.get();
  colorTarget.clearColor = _impl->clearColor;
  colorTarget.clear = true;
  colorTarget.store = true;

  if (!commandBuffer->beginRenderPass(&colorTarget, 1, nullptr)) {
    return false;
  }

  scene.renderScene(*commandBuffer);
  commandBuffer->endRenderPass();

  if (!_impl->renderTarget->download(*commandBuffer, _impl->cpuBuffer.data())) {
    return false;
  }

  return true;
}

const uint8_t *PhScene3dRenderer::pixels() const {
  return _impl->cpuBuffer.empty() ? nullptr : _impl->cpuBuffer.data();
}

size_t PhScene3dRenderer::pixelDataSize() const {
  return _impl->cpuBuffer.size();
}
