#include "PhRenderTextureResource.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhImage.hpp"
#include "PhPostProcessChain.hpp"
#include "PhReflection.hpp"
#include <cmath>
#include <cstring>
#include <vector>

namespace {

// The clear colour is authored in display space and the scene target is
// linear; see PhScene3dRenderer.
PhColor toLinear(const PhColor &c) {
  return PhColor(std::pow(c.r, 2.2f), std::pow(c.g, 2.2f), std::pow(c.b, 2.2f),
                 c.a);
}

bool matchesSize(const PhGpuTexture *texture, int width, int height) {
  return texture && texture->isValid() &&
         texture->width() == static_cast<uint32_t>(width) &&
         texture->height() == static_cast<uint32_t>(height);
}

PhGpuTextureFormat toGpuFormat(PhRenderTextureFormat format) {
  switch (format) {
  case PhRenderTextureFormat::RGBA16F:
    return PhGpuTextureFormat::RGBA16F;
  case PhRenderTextureFormat::RGBA32F:
    return PhGpuTextureFormat::RGBA32F;
  default:
    return PhGpuTextureFormat::RGBA8;
  }
}

// Subnormals come out as zero: they are far below what one 8-bit step can
// tell apart, which is all the caller does with the result.
float halfToFloat(uint16_t half) {
  const uint32_t sign = static_cast<uint32_t>(half & 0x8000u) << 16;
  const uint32_t exponent = (half >> 10) & 0x1fu;
  const uint32_t mantissa = half & 0x3ffu;
  uint32_t bits = sign;
  if (exponent == 0x1fu)
    bits |= 0x7f800000u | (mantissa << 13);
  else if (exponent != 0)
    bits |= ((exponent + 127 - 15) << 23) | (mantissa << 13);
  float value;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

// The colour target holds display-referred values, so this is a clamp and a
// round, nothing more. Written so NaN lands on zero.
uint8_t toUnorm8(float value) {
  const float clamped = value > 0.0f ? (value < 1.0f ? value : 1.0f) : 0.0f;
  return static_cast<uint8_t>(clamped * 255.0f + 0.5f);
}

} // namespace

struct PhRenderTextureResource::Impl {
  int width = 1920;
  int height = 1080;
  PhRenderTextureFormat format = PhRenderTextureFormat::RGBA8;
  PhColor clearColor = PhColor::Transparent;
  std::unique_ptr<PhGpuTexture> sceneTarget;
  std::unique_ptr<PhGpuTexture> depthTarget;
  PhPostProcessChain postProcess;
};

PhRenderTextureResource::PhRenderTextureResource()
    : _impl(std::make_unique<Impl>()) {}

PhRenderTextureResource::~PhRenderTextureResource() = default;

void PhRenderTextureResource::setWidth(int width) {
  if (_impl->width == width)
    return;
  _impl->width = width;
  _impl->sceneTarget.reset();
  _impl->depthTarget.reset();
  markGpuDirty();
}

int PhRenderTextureResource::getWidth() const { return _impl->width; }

void PhRenderTextureResource::setHeight(int height) {
  if (_impl->height == height)
    return;
  _impl->height = height;
  _impl->sceneTarget.reset();
  _impl->depthTarget.reset();
  markGpuDirty();
}

int PhRenderTextureResource::getHeight() const { return _impl->height; }

void PhRenderTextureResource::setSize(int width, int height) {
  setWidth(width);
  setHeight(height);
}

// Only the colour target changes; the scene and depth targets keep theirs.
void PhRenderTextureResource::setFormat(PhRenderTextureFormat format) {
  if (_impl->format == format)
    return;
  _impl->format = format;
  markGpuDirty();
}

PhRenderTextureFormat PhRenderTextureResource::getFormat() const {
  return _impl->format;
}

void PhRenderTextureResource::setClearColor(const PhColor &color) {
  _impl->clearColor = color;
}

PhColor PhRenderTextureResource::getClearColor() const {
  return _impl->clearColor;
}

PhGpuTexture *PhRenderTextureResource::getColorTarget() const {
  return getGpuTexture();
}

PhGpuTexture *PhRenderTextureResource::getDepthTarget() const {
  if (!_impl->depthTarget)
    const_cast<PhRenderTextureResource *>(this)->prepareGpuResources();
  return _impl->depthTarget.get();
}

PhGpuTexture *PhRenderTextureResource::getSceneTarget() const {
  // Also rebuilt here for a new clear colour, which the target is created for:
  // this is the render thread, so the setter never has to touch the GPU.
  if (!_impl->sceneTarget ||
      _impl->sceneTarget->clearColor() != getSceneClearColor())
    const_cast<PhRenderTextureResource *>(this)->prepareGpuResources();
  return _impl->sceneTarget.get();
}

PhColor PhRenderTextureResource::getSceneClearColor() const {
  return toLinear(_impl->clearColor);
}

PhPostProcessChain &PhRenderTextureResource::postProcessChain() {
  return _impl->postProcess;
}

bool PhRenderTextureResource::postProcess(PhGpuCommandBuffer &cb) {
  PhGpuTexture *scene = getSceneTarget();
  PhGpuTexture *color = getColorTarget();
  if (!scene || !color)
    return false;
  _impl->postProcess.setFormat(color->format());
  _impl->postProcess.setSize(_impl->width, _impl->height);
  return _impl->postProcess.render(cb, *scene, *color);
}

bool PhRenderTextureResource::isSelfEnabled() const { return true; }

void PhRenderTextureResource::prepareGpuResources() {
  if (_impl->width <= 0 || _impl->height <= 0)
    return;

  if (!isGpuReady() && !createColorTarget(_impl->width, _impl->height,
                                          toGpuFormat(_impl->format)))
    return;

  const PhColor sceneClear = getSceneClearColor();
  const bool sceneMatches =
      matchesSize(_impl->sceneTarget.get(), _impl->width, _impl->height) &&
      _impl->sceneTarget->clearColor() == sceneClear;
  const bool depthMatches =
      matchesSize(_impl->depthTarget.get(), _impl->width, _impl->height);
  if (sceneMatches && depthMatches)
    return;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;

  // The scene renders here in linear HDR; the post chain resolves it into the
  // sampled colour target. Single-sampled throughout, so the depth buffer can
  // be shared with the overlay pass that runs after tone mapping.
  if (!sceneMatches) {
    _impl->sceneTarget = gs->getDevice()->newTexture();
    _impl->sceneTarget->setType(PhGpuTextureType::Texture2D);
    _impl->sceneTarget->setFormat(PhPostProcessChain::HdrFormat);
    _impl->sceneTarget->setUsage(PhGpuTextureUsage::ColorTarget |
                                 PhGpuTextureUsage::Sampler);
    _impl->sceneTarget->setSize(_impl->width, _impl->height);
    _impl->sceneTarget->setMipLevels(1);
    _impl->sceneTarget->setClearColor(sceneClear);
    if (!_impl->sceneTarget->create())
      _impl->sceneTarget.reset();
  }

  if (!depthMatches) {
    _impl->depthTarget = gs->getDevice()->newTexture();
    _impl->depthTarget->setType(PhGpuTextureType::Texture2D);
    _impl->depthTarget->setFormat(PhGpuTextureFormat::D32F);
    _impl->depthTarget->setUsage(PhGpuTextureUsage::DepthStencilTarget);
    _impl->depthTarget->setSize(_impl->width, _impl->height);
    _impl->depthTarget->setMipLevels(1);
    if (!_impl->depthTarget->create())
      _impl->depthTarget.reset();
  }
}

std::shared_ptr<const PhImage> PhRenderTextureResource::acquireImage() const {
  PhGpuTexture *color = getColorTarget();
  if (!color || !color->isValid())
    return nullptr;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return nullptr;

  // Sized from the target itself: download() fills all of it, and a resize not
  // yet applied would otherwise overrun the image.
  const int width = static_cast<int>(color->width());
  const int height = static_cast<int>(color->height());
  const size_t pixels = static_cast<size_t>(width) * height;
  const PhGpuTextureFormat format = color->format();
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
  std::vector<uint8_t> raw;
  if (format != PhGpuTextureFormat::RGBA8)
    raw.resize(pixels * phTexelBytes(format));

  {
    // Serialize with scene rendering: a camera may be writing this target on a
    // runtime thread. download() submits its own command buffer and waits.
    std::lock_guard lock(PhGpuServer::renderMutex());
    auto commandBuffer = gs->getDevice()->acquireCommandBuffer();
    if (!commandBuffer || !commandBuffer->isValid())
      return nullptr;
    if (!color->download(*commandBuffer,
                         raw.empty() ? image->data() : raw.data()))
      return nullptr;
  }

  uint8_t *dst = image->data();
  if (format == PhGpuTextureFormat::RGBA16F) {
    for (size_t i = 0; i < pixels * 4; ++i) {
      uint16_t half;
      std::memcpy(&half, raw.data() + i * sizeof(half), sizeof(half));
      dst[i] = toUnorm8(halfToFloat(half));
    }
  } else if (format == PhGpuTextureFormat::RGBA32F) {
    for (size_t i = 0; i < pixels * 4; ++i) {
      float value;
      std::memcpy(&value, raw.data() + i * sizeof(value), sizeof(value));
      dst[i] = toUnorm8(value);
    }
  }
  return image;
}

void PhRenderTextureResource::onEnable() { prepareGpuResources(); }

// The base releases the colour target; the targets behind it go too, while the
// device that made them is still there to release them.
void PhRenderTextureResource::onDisable() {
  PhTextureResource::onDisable();
  _impl->sceneTarget.reset();
  _impl->depthTarget.reset();
  _impl->postProcess.invalidate();
}

PH_REGISTRATION {
  PhEnum<PhRenderTextureFormat>("RenderTextureFormat")
      .module("Resource")
      .value("RGBA8", PhRenderTextureFormat::RGBA8)
      .value("RGBA16F", PhRenderTextureFormat::RGBA16F)
      .value("RGBA32F", PhRenderTextureFormat::RGBA32F);

  PhType<PhRenderTextureResource>("RenderTextureResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhTextureResource>()
      .property("width", &PhRenderTextureResource::getWidth,
                &PhRenderTextureResource::setWidth)
      .property("height", &PhRenderTextureResource::getHeight,
                &PhRenderTextureResource::setHeight)
      .property("format", &PhRenderTextureResource::getFormat,
                &PhRenderTextureResource::setFormat)
      .property("clearColor", &PhRenderTextureResource::getClearColor,
                &PhRenderTextureResource::setClearColor);
}
