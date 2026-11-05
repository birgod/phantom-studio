#include "PhEnvironmentComponent3d.hpp"
#include "PhGpuTexture.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhTextureResource.hpp"
#include <algorithm>
#include <numbers>

struct PhEnvironmentComponent3d::Impl {
  PhResourceClaim<PhTextureResource> texture;
  PhEnvironmentLayout layout = PhEnvironmentLayout::Equirectangular;
  float intensity = 1.0f;
  PhColor tint = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float rotation = 0.0f;
  bool showBackground = true;
  PhToneMapping toneMapping = PhToneMapping::ACES;
  float exposure = 1.0f;
  float lightingIntensity = 1.0f;

  PhEnvironmentMap map;
  bool active = false;
};

PhEnvironmentComponent3d::PhEnvironmentComponent3d()
    : _impl(std::make_unique<Impl>()) {}
PhEnvironmentComponent3d::~PhEnvironmentComponent3d() = default;

void PhEnvironmentComponent3d::setTexture(
    PhSharedRef<PhTextureResource> texture) {
  if (_impl->texture.shared() == texture.shared())
    return;
  _impl->texture.set(texture.shared());
  _impl->texture.setActive(_impl->active);
  // A different image means the convolutions no longer describe it.
  _impl->map.markDirty();
  notifyPropertyChanged("texture");
}

PhSharedRef<PhTextureResource> PhEnvironmentComponent3d::getTexture() const {
  return _impl->texture.shared();
}

void PhEnvironmentComponent3d::setLayout(PhEnvironmentLayout layout) {
  if (_impl->layout == layout)
    return;
  _impl->layout = layout;
  _impl->map.markDirty();
  notifyPropertyChanged("layout");
}

PhEnvironmentLayout PhEnvironmentComponent3d::getLayout() const {
  return _impl->layout;
}

void PhEnvironmentComponent3d::setIntensity(float intensity) {
  intensity = std::max(intensity, 0.0f);
  if (_impl->intensity == intensity)
    return;
  _impl->intensity = intensity;
  notifyPropertyChanged("intensity");
}

float PhEnvironmentComponent3d::getIntensity() const {
  return _impl->intensity;
}

void PhEnvironmentComponent3d::setTint(const PhColor &tint) {
  if (_impl->tint == tint)
    return;
  _impl->tint = tint;
  notifyPropertyChanged("tint");
}

PhColor PhEnvironmentComponent3d::getTint() const { return _impl->tint; }

void PhEnvironmentComponent3d::setRotation(float degrees) {
  if (_impl->rotation == degrees)
    return;
  _impl->rotation = degrees;
  // Rotation is applied when the environment is read rather than baked into the
  // prefiltered maps, so turning the sky costs nothing.
  notifyPropertyChanged("rotation");
}

float PhEnvironmentComponent3d::getRotation() const { return _impl->rotation; }

void PhEnvironmentComponent3d::setShowBackground(bool show) {
  if (_impl->showBackground == show)
    return;
  _impl->showBackground = show;
  notifyPropertyChanged("showBackground");
}

void PhEnvironmentComponent3d::setToneMapping(PhToneMapping mode) {
  if (_impl->toneMapping == mode)
    return;
  _impl->toneMapping = mode;
  notifyPropertyChanged("toneMapping");
}

PhToneMapping PhEnvironmentComponent3d::getToneMapping() const {
  return _impl->toneMapping;
}

void PhEnvironmentComponent3d::setExposure(float exposure) {
  const float clamped = std::max(exposure, 0.0f);
  if (_impl->exposure == clamped)
    return;
  _impl->exposure = clamped;
  notifyPropertyChanged("exposure");
}

float PhEnvironmentComponent3d::getExposure() const { return _impl->exposure; }

bool PhEnvironmentComponent3d::getShowBackground() const {
  return _impl->showBackground;
}

void PhEnvironmentComponent3d::setLightingIntensity(float intensity) {
  intensity = std::max(intensity, 0.0f);
  if (_impl->lightingIntensity == intensity)
    return;
  _impl->lightingIntensity = intensity;
  notifyPropertyChanged("lightingIntensity");
}

float PhEnvironmentComponent3d::getLightingIntensity() const {
  return _impl->lightingIntensity;
}

PhEnvironmentMap &PhEnvironmentComponent3d::map() { return _impl->map; }

bool PhEnvironmentComponent3d::hasLiveContent() const {
  auto *texture = _impl->texture.get();
  return texture && texture->isLive();
}

bool PhEnvironmentComponent3d::getRenderData(
    PhEnvironmentRenderData &out) const {
  auto *texture = _impl->texture.get();
  if (!texture || !texture->isGpuReady())
    return false;
  auto *gpuTexture = texture->getGpuTexture();
  auto *sampler = texture->getGpuSampler();
  if (!gpuTexture || !sampler)
    return false;

  out.source = gpuTexture;
  out.sourceSampler = sampler;

  // The prefiltered maps are offered only once they hold a finished
  // convolution. They are created before the pipelines that fill them, so
  // between those two moments they are real textures full of nothing, and a
  // material that sampled them would show whatever the GPU had left there.
  // Until then the backdrop still draws -- it reads the source directly -- and
  // the shading falls back to the flat ambient colour.
  if (_impl->map.isReady()) {
    out.irradiance = _impl->map.irradiance();
    out.reflection = _impl->map.reflection();
    out.mapSampler = _impl->map.sampler();
    out.reflectionMipCount = _impl->map.reflectionMipCount();
  }
  out.layout = _impl->layout;
  out.tint = _impl->tint;
  out.intensity = _impl->intensity;
  out.lightingIntensity = _impl->lightingIntensity;
  out.rotation = _impl->rotation * (std::numbers::pi_v<float> / 180.0f);
  out.showBackground = _impl->showBackground;
  out.toneMapping = _impl->toneMapping;
  out.exposure = _impl->exposure;
  return true;
}

void PhEnvironmentComponent3d::onLoad() {
  PhComponent3d::onLoad();
  _impl->active = true;
  _impl->texture.setActive(true);
  _impl->map.markDirty();
}

void PhEnvironmentComponent3d::onUnload() {
  _impl->active = false;
  _impl->texture.setActive(false);
  PhComponent3d::onUnload();
}

PH_REGISTRATION {
  PhType<PhEnvironmentComponent3d>("EnvironmentComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Environment")
      .type_meta(PhMeta::PresetCategory, "Rendering")
      .begin_enum<PhEnvironmentLayout>("EnvironmentLayout")
      .value("Equirectangular", PhEnvironmentLayout::Equirectangular)
      .value("CubemapCross", PhEnvironmentLayout::CubemapCross)
      .value("Domemaster", PhEnvironmentLayout::Domemaster)
      .end_enum()
      .property("texture", &PhEnvironmentComponent3d::getTexture,
                &PhEnvironmentComponent3d::setTexture)
      .property("layout", &PhEnvironmentComponent3d::getLayout,
                &PhEnvironmentComponent3d::setLayout)
      .property("intensity", &PhEnvironmentComponent3d::getIntensity,
                &PhEnvironmentComponent3d::setIntensity)
      .property("tint", &PhEnvironmentComponent3d::getTint,
                &PhEnvironmentComponent3d::setTint)
      .property("rotation", &PhEnvironmentComponent3d::getRotation,
                &PhEnvironmentComponent3d::setRotation)
      .begin_enum<PhToneMapping>("ToneMapping")
      .value("None", PhToneMapping::None)
      .value("Reinhard", PhToneMapping::Reinhard)
      .value("ACES", PhToneMapping::ACES)
      .end_enum()
      .property(
          "toneMapping",
          [](const PhEnvironmentComponent3d &e) {
            return static_cast<int>(e.getToneMapping());
          },
          [](PhEnvironmentComponent3d &e, int v) {
            e.setToneMapping(static_cast<PhToneMapping>(v));
          })
      .meta(PhMeta::Enum, "ToneMapping")
      .property("exposure", &PhEnvironmentComponent3d::getExposure,
                &PhEnvironmentComponent3d::setExposure)
      .property("showBackground", &PhEnvironmentComponent3d::getShowBackground,
                &PhEnvironmentComponent3d::setShowBackground)
      .property("lightingIntensity",
                &PhEnvironmentComponent3d::getLightingIntensity,
                &PhEnvironmentComponent3d::setLightingIntensity);
}
