#include "scene/3d/components/PhEnvironmentComponent3d.hpp"

#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <numbers>

struct PhEnvironmentComponent3d::Impl {
  PhRef<PhTextureResource> texture;
  PhEnvironmentLayout layout = PhEnvironmentLayout::Equirectangular;
  float intensity = 1.0f;
  PhColor tint = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float rotation = 0.0f;
  bool showBackground = true;
  PhToneMapping toneMapping = PhToneMapping::ACES;
  float exposure = 1.0f;
  EnvironmentUnit unit = EnvironmentUnit::Relative;
  float lightingIntensity = 1.0f;

  PhEnvironmentMap map;
};

PhEnvironmentComponent3d::PhEnvironmentComponent3d()
    : _impl(std::make_unique<Impl>()) {}
PhEnvironmentComponent3d::~PhEnvironmentComponent3d() = default;

void PhEnvironmentComponent3d::setTexture(PhRef<PhTextureResource> texture) {
  if (_impl->texture.shared() == texture.shared())
    return;
  _impl->texture = texture.shared();
  // A different image means the convolutions no longer describe it.
  _impl->map.markDirty();
  notifyPropertyChanged("texture");
}

PhRef<PhTextureResource> PhEnvironmentComponent3d::texture() const {
  return _impl->texture.shared();
}

void PhEnvironmentComponent3d::setLayout(PhEnvironmentLayout layout) {
  if (_impl->layout == layout)
    return;
  _impl->layout = layout;
  _impl->map.markDirty();
  notifyPropertyChanged("layout");
}

PhEnvironmentLayout PhEnvironmentComponent3d::layout() const {
  return _impl->layout;
}

void PhEnvironmentComponent3d::setIntensity(float intensity) {
  intensity = std::max(intensity, 0.0f);
  if (_impl->intensity == intensity)
    return;
  _impl->intensity = intensity;
  notifyPropertyChanged("intensity");
}

float PhEnvironmentComponent3d::intensity() const { return _impl->intensity; }

void PhEnvironmentComponent3d::setTint(const PhColor &tint) {
  if (_impl->tint == tint)
    return;
  _impl->tint = tint;
  notifyPropertyChanged("tint");
}

PhColor PhEnvironmentComponent3d::tint() const { return _impl->tint; }

void PhEnvironmentComponent3d::setRotation(float degrees) {
  if (_impl->rotation == degrees)
    return;
  _impl->rotation = degrees;
  // Rotation is applied when the environment is read rather than baked into the
  // prefiltered maps, so turning the sky costs nothing.
  notifyPropertyChanged("rotation");
}

float PhEnvironmentComponent3d::rotation() const { return _impl->rotation; }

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

PhToneMapping PhEnvironmentComponent3d::toneMapping() const {
  return _impl->toneMapping;
}

void PhEnvironmentComponent3d::setUnit(EnvironmentUnit unit) {
  if (_impl->unit == unit)
    return;
  _impl->unit = unit;
  notifyPropertyChanged("unit");
}

PhEnvironmentComponent3d::EnvironmentUnit
PhEnvironmentComponent3d::unit() const {
  return _impl->unit;
}

void PhEnvironmentComponent3d::setExposure(float exposure) {
  const float clamped = std::max(exposure, 0.0f);
  if (_impl->exposure == clamped)
    return;
  _impl->exposure = clamped;
  notifyPropertyChanged("exposure");
}

float PhEnvironmentComponent3d::exposure() const { return _impl->exposure; }

bool PhEnvironmentComponent3d::showBackground() const {
  return _impl->showBackground;
}

void PhEnvironmentComponent3d::setLightingIntensity(float intensity) {
  intensity = std::max(intensity, 0.0f);
  if (_impl->lightingIntensity == intensity)
    return;
  _impl->lightingIntensity = intensity;
  notifyPropertyChanged("lightingIntensity");
}

float PhEnvironmentComponent3d::lightingIntensity() const {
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
  auto *gpuTexture = texture->gpuTexture();
  auto *sampler = texture->gpuSampler();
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
  out.isInUnits = _impl->unit != EnvironmentUnit::Relative;
  return true;
}

void PhEnvironmentComponent3d::onLoad() {
  PhComponent3d::onLoad();
  _impl->map.markDirty();
}

void PhEnvironmentComponent3d::onUnload() { PhComponent3d::onUnload(); }

PH_REGISTRATION {
  PhType<PhEnvironmentComponent3d>("EnvironmentComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Environment")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .beginEnum<PhEnvironmentLayout>("EnvironmentLayout")
      .value("Equirectangular", PhEnvironmentLayout::Equirectangular)
      .value("CubemapCross", PhEnvironmentLayout::CubemapCross)
      .value("Domemaster", PhEnvironmentLayout::Domemaster)
      .endEnum()
      .property("texture", &PhEnvironmentComponent3d::texture,
                &PhEnvironmentComponent3d::setTexture)
      .property("layout", &PhEnvironmentComponent3d::layout,
                &PhEnvironmentComponent3d::setLayout)
      .property("intensity", &PhEnvironmentComponent3d::intensity,
                &PhEnvironmentComponent3d::setIntensity)
      .beginEnum<PhEnvironmentComponent3d::EnvironmentUnit>("EnvironmentUnit")
      .value("Relative", PhEnvironmentComponent3d::EnvironmentUnit::Relative)
      .value("Nit", PhEnvironmentComponent3d::EnvironmentUnit::Nit)
      .endEnum()
      .property("unit", &PhEnvironmentComponent3d::unit,
                &PhEnvironmentComponent3d::setUnit)
      .meta(PhMeta::Description,
            "What the intensity counts. Relative surroundings are as bright in "
            "every camera. In nits they go by the camera's exposure, as lights "
            "with a unit do: the intensity is how bright the picture's white "
            "is, of a clear sky about 8000")
      .property("tint", &PhEnvironmentComponent3d::tint,
                &PhEnvironmentComponent3d::setTint)
      .property("rotation", &PhEnvironmentComponent3d::rotation,
                &PhEnvironmentComponent3d::setRotation)
      .meta(PhMeta::Unit, "deg")
      .beginEnum<PhToneMapping>("ToneMapping")
      .value("None", PhToneMapping::None)
      .value("Reinhard", PhToneMapping::Reinhard)
      .value("ACES", PhToneMapping::ACES)
      .value("Neutral", PhToneMapping::Neutral)
      .value("AgX", PhToneMapping::AgX)
      .value("AgXGolden", PhToneMapping::AgXGolden)
      .value("AgXPunchy", PhToneMapping::AgXPunchy)
      .value("GT7", PhToneMapping::GT7)
      .endEnum()
      .property("toneMapping", &PhEnvironmentComponent3d::toneMapping,
                &PhEnvironmentComponent3d::setToneMapping)
      .meta(PhMeta::Description,
            "How the light is fitted into what a display shows. ACES has the "
            "most contrast. Neutral keeps a surface's own colour, for "
            "products. AgX lets bright colours go to white as film does, and "
            "GT7 holds their hue longer. A View Transform takes its place.")
      .property("exposure", &PhEnvironmentComponent3d::exposure,
                &PhEnvironmentComponent3d::setExposure)
      .property("showBackground", &PhEnvironmentComponent3d::showBackground,
                &PhEnvironmentComponent3d::setShowBackground)
      .property("lightingIntensity",
                &PhEnvironmentComponent3d::lightingIntensity,
                &PhEnvironmentComponent3d::setLightingIntensity);
}
