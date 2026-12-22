#include "resource/texture/PhRenderTextureResource.hpp"

#include "PhEngine.hpp"
#include "core/PhColorSpace.hpp"
#include "core/PhImage.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhLensWarp.hpp"
#include "render/PhPostProcessChain.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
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

// A signal value to 8 bits: a clamp and a round. Written so NaN lands on zero.
uint8_t toUnorm8(float value) {
  const float clamped = value > 0.0f ? (value < 1.0f ? value : 1.0f) : 0.0f;
  return static_cast<uint8_t>(clamped * 255.0f + 0.5f);
}

// A float colour target holds linear light (phHoldsLinearLight): as an SDR
// picture it is toned down to fit and 2.2-encoded, as the shaders do it.
void linearToRgba8(const float rgba[4], uint8_t out[4]) {
  const PhRgbF sdr = phToneMapToSdr({std::isfinite(rgba[0]) ? rgba[0] : 0.0f,
                                     std::isfinite(rgba[1]) ? rgba[1] : 0.0f,
                                     std::isfinite(rgba[2]) ? rgba[2] : 0.0f});
  out[0] = toUnorm8(std::pow(sdr.r, 1.0f / 2.2f));
  out[1] = toUnorm8(std::pow(sdr.g, 1.0f / 2.2f));
  out[2] = toUnorm8(std::pow(sdr.b, 1.0f / 2.2f));
  out[3] = toUnorm8(rgba[3]);
}

struct Settings {
  int width = 1920;
  int height = 1080;
  PhRenderTextureFormat format = PhRenderTextureFormat::RGBA8;
  PhColor clearColor = PhColor::Transparent;
  bool mipmaps = false;
  PhGpuSampleCount sampleCount = PhGpuSampleCount::Count1;
};

// The most the device does at or below `wanted`, for both of the scene pass's
// attachments.
PhGpuSampleCount supportedSampleCount(const PhGpuDevice &device,
                                      PhGpuSampleCount wanted) {
  for (auto count : {PhGpuSampleCount::Count8, PhGpuSampleCount::Count4,
                     PhGpuSampleCount::Count2})
    if (count <= wanted &&
        device.supportsSampleCount(PhPostProcessChain::HdrFormat, count) &&
        device.supportsSampleCount(PhGpuTextureFormat::D32F, count))
      return count;
  return PhGpuSampleCount::Count1;
}

bool matchesTarget(const PhGpuTexture *texture, int width, int height,
                   PhGpuSampleCount sampleCount) {
  return matchesSize(texture, width, height) &&
         texture->sampleCount() == sampleCount;
}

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
  // What a multisampled scene pass draws into before its colour is resolved
  // into sceneTarget. Null while the pass is single-sampled.
  std::unique_ptr<PhGpuTexture> msaaSceneTarget;
  std::unique_ptr<PhGpuTexture> msaaDepthTarget;
  // Set once a 3D camera asks for the scene or depth target. A canvas only
  // writes the colour target, and should not pay for an HDR target and a depth
  // buffer it never draws into.
  bool sceneTargetsWanted = false;
  PhPostProcessChain postProcess;
  std::unique_ptr<PhLensWarp> lensWarp;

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

int PhRenderTextureResource::width() const {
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

int PhRenderTextureResource::height() const {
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

PhRenderTextureFormat PhRenderTextureResource::format() const {
  return _impl->requestedSettings().format;
}

void PhRenderTextureResource::setClearColor(const PhColor &color) {
  std::lock_guard lock(_impl->settingsMutex);
  _impl->requested.clearColor = color;
}

PhColor PhRenderTextureResource::clearColor() const {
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

bool PhRenderTextureResource::mipmaps() const {
  return _impl->requestedSettings().mipmaps;
}

void PhRenderTextureResource::setSampleCount(PhGpuSampleCount count) {
  std::lock_guard lock(_impl->settingsMutex);
  _impl->requested.sampleCount = count;
}

PhGpuSampleCount PhRenderTextureResource::sampleCount() const {
  return _impl->msaaSceneTarget ? _impl->msaaSceneTarget->sampleCount()
                                : PhGpuSampleCount::Count1;
}

PhGpuTexture *PhRenderTextureResource::msaaSceneTarget() const {
  return _impl->msaaSceneTarget.get();
}

PhGpuTexture *PhRenderTextureResource::msaaDepthTarget() const {
  return _impl->msaaDepthTarget.get();
}

PhGpuTexture *PhRenderTextureResource::colorTarget() const {
  return gpuTexture();
}

PhGpuTexture *PhRenderTextureResource::depthTarget() const {
  if (!_impl->depthTarget) {
    _impl->sceneTargetsWanted = true;
    const_cast<PhRenderTextureResource *>(this)->prepareGpuResources();
  }
  return _impl->depthTarget.get();
}

PhGpuTexture *PhRenderTextureResource::sceneTarget() const {
  if (!_impl->sceneTarget) {
    _impl->sceneTargetsWanted = true;
    const_cast<PhRenderTextureResource *>(this)->prepareGpuResources();
  }
  return _impl->sceneTarget.get();
}

PhColor PhRenderTextureResource::sceneClearColor() const {
  return toSceneClear(_impl->applied.clearColor);
}

PhLensWarp &PhRenderTextureResource::lensWarp() {
  if (!_impl->lensWarp)
    _impl->lensWarp = std::make_unique<PhLensWarp>();
  return *_impl->lensWarp;
}

void PhRenderTextureResource::releaseLensWarp() { _impl->lensWarp.reset(); }

PhPostProcessChain &PhRenderTextureResource::postProcessChain() {
  return _impl->postProcess;
}

bool PhRenderTextureResource::postProcess(PhGpuCommandBuffer &cb) {
  PhGpuTexture *scene = sceneTarget();
  PhGpuTexture *color = colorTarget();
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
  if (PhGpuTexture *color = colorTarget(); color && color->isValid())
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

  // isGpuReady() first: gpuTexture() on a texture that is not ready would
  // come back to prepareGpuResources().
  const PhGpuTextureFormat colorFormat = toGpuFormat(settings.format);
  const uint32_t mipLevels = mipLevelsFor(width, height, settings.mipmaps);
  const PhGpuTexture *current = isGpuReady() ? gpuTexture() : nullptr;
  if ((!matchesSize(current, width, height) ||
       current->format() != colorFormat || current->mipLevels() != mipLevels) &&
      !createColorTarget(width, height, colorFormat, mipLevels))
    return;

  if (!_impl->sceneTargetsWanted)
    return;

  const PhColor sceneClear = sceneClearColor();
  const bool sceneMatches =
      matchesSize(_impl->sceneTarget.get(), width, height) &&
      _impl->sceneTarget->clearColor() == sceneClear;
  const bool depthMatches =
      matchesSize(_impl->depthTarget.get(), width, height);

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return;
  PhGpuDevice &device = *gs->device();

  // Multisampled, the scene pass draws into a pair of its own and only its
  // colour is resolved into the scene target -- a depth buffer cannot be
  // resolved -- so the overlay pass gets a depth buffer of its own, empty.
  const PhGpuSampleCount sampleCount =
      supportedSampleCount(device, settings.sampleCount);
  if (sampleCount == PhGpuSampleCount::Count1) {
    _impl->msaaSceneTarget.reset();
    _impl->msaaDepthTarget.reset();
  } else {
    if (!matchesTarget(_impl->msaaSceneTarget.get(), width, height,
                       sampleCount) ||
        _impl->msaaSceneTarget->clearColor() != sceneClear) {
      _impl->msaaSceneTarget = device.newTexture();
      _impl->msaaSceneTarget->setType(PhGpuTextureType::Texture2D);
      _impl->msaaSceneTarget->setFormat(PhPostProcessChain::HdrFormat);
      _impl->msaaSceneTarget->setUsage(PhGpuTextureUsage::ColorTarget);
      _impl->msaaSceneTarget->setSize(width, height);
      _impl->msaaSceneTarget->setMipLevels(1);
      _impl->msaaSceneTarget->setSampleCount(sampleCount);
      _impl->msaaSceneTarget->setClearColor(sceneClear);
      if (!_impl->msaaSceneTarget->create())
        _impl->msaaSceneTarget.reset();
    }
    if (!matchesTarget(_impl->msaaDepthTarget.get(), width, height,
                       sampleCount)) {
      _impl->msaaDepthTarget = device.newTexture();
      _impl->msaaDepthTarget->setType(PhGpuTextureType::Texture2D);
      _impl->msaaDepthTarget->setFormat(PhGpuTextureFormat::D32F);
      _impl->msaaDepthTarget->setUsage(PhGpuTextureUsage::DepthStencilTarget);
      _impl->msaaDepthTarget->setSize(width, height);
      _impl->msaaDepthTarget->setMipLevels(1);
      _impl->msaaDepthTarget->setSampleCount(sampleCount);
      if (!_impl->msaaDepthTarget->create())
        _impl->msaaDepthTarget.reset();
    }
    // Half a pair is no pass at all.
    if (!_impl->msaaSceneTarget || !_impl->msaaDepthTarget) {
      _impl->msaaSceneTarget.reset();
      _impl->msaaDepthTarget.reset();
    }
  }

  // The scene renders here in linear HDR; the post chain resolves it into the
  // sampled colour target. Single-sampled, so the depth buffer can be shared
  // with the overlay pass that runs after tone mapping.
  if (!sceneMatches) {
    _impl->sceneTarget = device.newTexture();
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
    _impl->depthTarget = device.newTexture();
    _impl->depthTarget->setType(PhGpuTextureType::Texture2D);
    _impl->depthTarget->setFormat(PhGpuTextureFormat::D32F);
    _impl->depthTarget->setUsage(PhGpuTextureUsage::DepthStencilTarget |
                                 PhGpuTextureUsage::Sampler);
    _impl->depthTarget->setSize(width, height);
    _impl->depthTarget->setMipLevels(1);
    if (!_impl->depthTarget->create())
      _impl->depthTarget.reset();
  }
}

std::shared_ptr<const PhImage> PhRenderTextureResource::acquireImage() const {
  return acquireImage(std::stop_token());
}

std::shared_ptr<const PhImage>
PhRenderTextureResource::acquireImage(std::stop_token stop) const {
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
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
    std::unique_lock lock(PhGpuServer::renderMutex(), std::defer_lock);
    while (!lock.try_lock_for(std::chrono::milliseconds(5)))
      if (stop.stop_requested())
        return nullptr;
    const_cast<PhRenderTextureResource *>(this)->syncTargets();
    PhGpuTexture *color = colorTarget();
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

    auto commandBuffer = gs->device()->acquireCommandBuffer();
    if (!commandBuffer || !commandBuffer->isValid())
      return nullptr;
    if (!color->download(*commandBuffer,
                         raw.empty() ? image->data() : raw.data()))
      return nullptr;
  }

  uint8_t *dst = image->data();
  if (format == PhGpuTextureFormat::RGBA16F) {
    for (size_t p = 0; p < pixels; ++p) {
      uint16_t half[4];
      std::memcpy(half, raw.data() + p * sizeof(half), sizeof(half));
      const float rgba[4] = {halfToFloat(half[0]), halfToFloat(half[1]),
                             halfToFloat(half[2]), halfToFloat(half[3])};
      linearToRgba8(rgba, dst + p * 4);
    }
  } else if (format == PhGpuTextureFormat::RGBA32F) {
    for (size_t p = 0; p < pixels; ++p) {
      float rgba[4];
      std::memcpy(rgba, raw.data() + p * sizeof(rgba), sizeof(rgba));
      linearToRgba8(rgba, dst + p * 4);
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
  _impl->msaaSceneTarget.reset();
  _impl->msaaDepthTarget.reset();
  _impl->lensWarp.reset();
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
      .base<PhTextureResource>()
      .property("width", &PhRenderTextureResource::width,
                &PhRenderTextureResource::setWidth)
      .property("height", &PhRenderTextureResource::height,
                &PhRenderTextureResource::setHeight)
      .property("format", &PhRenderTextureResource::format,
                &PhRenderTextureResource::setFormat)
      .property("clearColor", &PhRenderTextureResource::clearColor,
                &PhRenderTextureResource::setClearColor)
      .property("mipmaps", &PhRenderTextureResource::mipmaps,
                &PhRenderTextureResource::setMipmaps)
      .meta(PhMeta::Description,
            "Keeps smaller copies of every frame, for a surface that shows "
            "the texture smaller than it is -- a far wall, a screen at an "
            "angle. Without them thin lines and text break up into jagged "
            "noise there. Costs a third more memory and a little GPU time "
            "per frame.");
}
