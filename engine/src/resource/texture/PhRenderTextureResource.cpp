#include "PhRenderTextureResource.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhImage.hpp"
#include "PhPostProcessChain.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

namespace {

// The clear colour is authored in display space, straight, and the scene
// target is linear and premultiplied; see PhScene3dRenderer.
PhColor toSceneClear(const PhColor &c) {
  return PhColor(std::pow(c.r, 2.2f) * c.a, std::pow(c.g, 2.2f) * c.a,
                 std::pow(c.b, 2.2f) * c.a, c.a);
}

// Down to 1x1 along the longer side.
uint32_t mipLevelsFor(int width, int height, bool mipmaps) {
  return mipmaps ? static_cast<uint32_t>(std::bit_width(
                       static_cast<uint32_t>(std::max(width, height))))
                 : 1u;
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

struct Settings {
  int width = 1920;
  int height = 1080;
  PhRenderTextureFormat format = PhRenderTextureFormat::RGBA8;
  PhColor clearColor = PhColor::Transparent;
  bool mipmaps = false;
};

} // namespace

struct PhRenderTextureResource::Impl {
  // What the setters ask for. Written from the editor while a camera may be
  // rendering into the targets on another thread, so it is only ever recorded
  // here and never touches the GPU.
  mutable std::mutex settingsMutex;
  Settings requested;
  // What the targets are built to. Changes only in syncTargets(), under the
  // GPU lock, so a frame never has its targets swapped out halfway through.
  Settings applied;
  bool hasApplied = false;

  std::unique_ptr<PhGpuTexture> sceneTarget;
  std::unique_ptr<PhGpuTexture> depthTarget;
  // Set once a 3D camera asks for the scene or depth target. A canvas only
  // writes the colour target, and should not pay for an HDR target and a depth
  // buffer it never draws into.
  bool sceneTargetsWanted = false;
  PhPostProcessChain postProcess;

  Settings requestedSettings() const {
    std::lock_guard lock(settingsMutex);
    return requested;
  }
};

PhRenderTextureResource::PhRenderTextureResource()
    : PhTextureResource(PhTextureWrap::ClampToEdge),
      _impl(std::make_unique<Impl>()) {}

PhRenderTextureResource::~PhRenderTextureResource() = default;

void PhRenderTextureResource::setWidth(int width) {
  {
    std::lock_guard lock(_impl->settingsMutex);
    if (_impl->requested.width == width)
      return;
    _impl->requested.width = width;
  }
  markDirty();
}

int PhRenderTextureResource::getWidth() const {
  return _impl->requestedSettings().width;
}

void PhRenderTextureResource::setHeight(int height) {
  {
    std::lock_guard lock(_impl->settingsMutex);
    if (_impl->requested.height == height)
      return;
    _impl->requested.height = height;
  }
  markDirty();
}

int PhRenderTextureResource::getHeight() const {
  return _impl->requestedSettings().height;
}

void PhRenderTextureResource::setSize(int width, int height) {
  {
    std::lock_guard lock(_impl->settingsMutex);
    if (_impl->requested.width == width && _impl->requested.height == height)
      return;
    // Together, so a sync in between never builds the targets half resized.
    _impl->requested.width = width;
    _impl->requested.height = height;
  }
  markDirty();
}

void PhRenderTextureResource::setFormat(PhRenderTextureFormat format) {
  {
    std::lock_guard lock(_impl->settingsMutex);
    if (_impl->requested.format == format)
      return;
    _impl->requested.format = format;
  }
  markDirty();
}

PhRenderTextureFormat PhRenderTextureResource::getFormat() const {
  return _impl->requestedSettings().format;
}

void PhRenderTextureResource::setClearColor(const PhColor &color) {
  std::lock_guard lock(_impl->settingsMutex);
  _impl->requested.clearColor = color;
}

PhColor PhRenderTextureResource::getClearColor() const {
  return _impl->requestedSettings().clearColor;
}

void PhRenderTextureResource::setMipmaps(bool enabled) {
  {
    std::lock_guard lock(_impl->settingsMutex);
    if (_impl->requested.mipmaps == enabled)
      return;
    _impl->requested.mipmaps = enabled;
  }
  markDirty();
}

bool PhRenderTextureResource::getMipmaps() const {
  return _impl->requestedSettings().mipmaps;
}

PhGpuTexture *PhRenderTextureResource::getColorTarget() const {
  return getGpuTexture();
}

PhGpuTexture *PhRenderTextureResource::getDepthTarget() const {
  if (!_impl->depthTarget) {
    _impl->sceneTargetsWanted = true;
    const_cast<PhRenderTextureResource *>(this)->prepareGpuResources();
  }
  return _impl->depthTarget.get();
}

PhGpuTexture *PhRenderTextureResource::getSceneTarget() const {
  if (!_impl->sceneTarget) {
    _impl->sceneTargetsWanted = true;
    const_cast<PhRenderTextureResource *>(this)->prepareGpuResources();
  }
  return _impl->sceneTarget.get();
}

PhColor PhRenderTextureResource::getSceneClearColor() const {
  return toSceneClear(_impl->applied.clearColor);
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
  _impl->postProcess.setSize(static_cast<int>(color->width()),
                             static_cast<int>(color->height()));
  return _impl->postProcess.render(cb, *scene, *color);
}

void PhRenderTextureResource::generateMipmaps(PhGpuCommandBuffer &cb) {
  // The built target's, not the setting: a setting changed this frame has
  // not been applied yet.
  if (PhGpuTexture *color = getColorTarget(); color && color->isValid())
    cb.generateMipmaps(*color);
}

bool PhRenderTextureResource::isSelfEnabled() const { return true; }

void PhRenderTextureResource::syncTargets() {
  _impl->applied = _impl->requestedSettings();
  _impl->hasApplied = true;
  buildTargets();
}

// Builds whatever is missing to the settings already applied, never to newly
// requested ones: this also runs mid-frame, from a getter finding a target
// gone, and must not resize the ones the frame already holds. The first build
// is the exception, as nothing has been applied yet.
void PhRenderTextureResource::prepareGpuResources() {
  if (!_impl->hasApplied) {
    _impl->applied = _impl->requestedSettings();
    _impl->hasApplied = true;
  }
  buildTargets();
}

void PhRenderTextureResource::buildTargets() {
  const Settings &settings = _impl->applied;
  const int width = settings.width;
  const int height = settings.height;
  if (width <= 0 || height <= 0)
    return;

  // isGpuReady() first: getGpuTexture() on a texture that is not ready would
  // come back to prepareGpuResources().
  const PhGpuTextureFormat colorFormat = toGpuFormat(settings.format);
  const uint32_t mipLevels = mipLevelsFor(width, height, settings.mipmaps);
  const PhGpuTexture *current = isGpuReady() ? getGpuTexture() : nullptr;
  if ((!matchesSize(current, width, height) ||
       current->format() != colorFormat || current->mipLevels() != mipLevels) &&
      !createColorTarget(width, height, colorFormat, mipLevels))
    return;

  if (!_impl->sceneTargetsWanted)
    return;

  const PhColor sceneClear = getSceneClearColor();
  const bool sceneMatches =
      matchesSize(_impl->sceneTarget.get(), width, height) &&
      _impl->sceneTarget->clearColor() == sceneClear;
  const bool depthMatches =
      matchesSize(_impl->depthTarget.get(), width, height);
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
    _impl->sceneTarget->setSize(width, height);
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
    _impl->depthTarget->setSize(width, height);
    _impl->depthTarget->setMipLevels(1);
    if (!_impl->depthTarget->create())
      _impl->depthTarget.reset();
  }
}

std::shared_ptr<const PhImage> PhRenderTextureResource::acquireImage() const {
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return nullptr;

  std::shared_ptr<PhImage> image;
  std::vector<uint8_t> raw;
  size_t pixels = 0;
  PhGpuTextureFormat format = PhGpuTextureFormat::RGBA8;
  {
    // Serialize with scene rendering: a camera may be writing this target on a
    // runtime thread. Synced here too, so a target no camera renders into
    // still follows its settings. download() submits its own command buffer
    // and waits.
    std::lock_guard lock(PhGpuServer::renderMutex());
    const_cast<PhRenderTextureResource *>(this)->syncTargets();
    PhGpuTexture *color = getColorTarget();
    if (!color || !color->isValid())
      return nullptr;

    // Sized from the target itself: download() fills all of it.
    const int width = static_cast<int>(color->width());
    const int height = static_cast<int>(color->height());
    pixels = static_cast<size_t>(width) * height;
    format = color->format();
    image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
    if (format != PhGpuTextureFormat::RGBA8)
      raw.resize(pixels * phTexelBytes(format));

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
  // Nothing is built any more, so the next build takes the settings as they
  // are by then, and only the targets its users ask for again.
  _impl->hasApplied = false;
  _impl->sceneTargetsWanted = false;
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
                &PhRenderTextureResource::setClearColor)
      .property("mipmaps", &PhRenderTextureResource::getMipmaps,
                &PhRenderTextureResource::setMipmaps)
      .meta(PhMeta::Description,
            "Keeps smaller copies of every frame, for a surface that shows "
            "the texture smaller than it is -- a far wall, a screen at an "
            "angle. Without them thin lines and text break up into jagged "
            "noise there. Costs a third more memory and a little GPU time "
            "per frame.");
}
