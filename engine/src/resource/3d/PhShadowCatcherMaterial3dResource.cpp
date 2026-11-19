#include "resource/3d/PhShadowCatcherMaterial3dResource.hpp"

#include "core/PhByteArray.hpp"
#include "core/PhSnapshot.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>

namespace {

// Must match MaterialBlock in surface_shadow_catcher.frag.hlsl.
struct ShadowCatcherBlock {
  float shadowColor[4]; // rgb=linear colour, a=strength
  float cameraPos[4];
};

} // namespace

// What a draw reads, written by the setters on the engine's thread. ⚠️ A
// setter that writes here calls publish(), or the change is never drawn.
struct ShadowCatcherMaterialParams {
  float strength = 1.0f;
  PhColor color = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
};

struct PhShadowCatcherMaterial3dResource::Impl : ShadowCatcherMaterialParams {
  // The values as of the last setter, replaced whole: a draw on a scene's
  // thread reads one version from start to end.
  PhSnapshot<ShadowCatcherMaterialParams> drawn{
      std::make_shared<const ShadowCatcherMaterialParams>()};
  void publish() {
    drawn.set(std::make_shared<const ShadowCatcherMaterialParams>(
        static_cast<const ShadowCatcherMaterialParams &>(*this)));
  }
};

PhShadowCatcherMaterial3dResource::PhShadowCatcherMaterial3dResource()
    : _impl(std::make_unique<Impl>()) {}

PhShadowCatcherMaterial3dResource::~PhShadowCatcherMaterial3dResource() =
    default;

float PhShadowCatcherMaterial3dResource::getShadowStrength() const {
  return _impl->strength;
}

void PhShadowCatcherMaterial3dResource::setShadowStrength(float strength) {
  strength = std::clamp(strength, 0.0f, 1.0f);
  if (_impl->strength == strength)
    return;
  _impl->strength = strength;
  _impl->publish();
  notifyPropertyChanged("shadowStrength");
}

PhColor PhShadowCatcherMaterial3dResource::getShadowColor() const {
  return _impl->color;
}

void PhShadowCatcherMaterial3dResource::setShadowColor(const PhColor &color) {
  _impl->color = color;
  _impl->publish();
  notifyPropertyChanged("shadowColor");
}

void PhShadowCatcherMaterial3dResource::bindParameters(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  const auto p = _impl->drawn.get();
  ShadowCatcherBlock block{};
  // Authored in display space, drawn into a linear target (as unlit colours
  // are).
  block.shadowColor[0] = std::pow(p->color.r, 2.2f);
  block.shadowColor[1] = std::pow(p->color.g, 2.2f);
  block.shadowColor[2] = std::pow(p->color.b, 2.2f);
  block.shadowColor[3] = p->strength;
  block.cameraPos[0] = ctx.cameraPosition.x();
  block.cameraPos[1] = ctx.cameraPosition.y();
  block.cameraPos[2] = ctx.cameraPosition.z();
  PhByteArray data(reinterpret_cast<const uint8_t *>(&block), sizeof(block));
  cb.pushFragmentUniformData(0, data);
}

PH_REGISTRATION {
  PhType<PhShadowCatcherMaterial3dResource>("ShadowCatcherMaterial3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhSurfaceMaterial3dResource>()
      .property("shadowStrength",
                &PhShadowCatcherMaterial3dResource::getShadowStrength,
                &PhShadowCatcherMaterial3dResource::setShadowStrength)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 1.0f)
      .meta(PhMeta::Description,
            "How much of the shadow shows: 1 is as dark as the lights say.")
      .property("shadowColor",
                &PhShadowCatcherMaterial3dResource::getShadowColor,
                &PhShadowCatcherMaterial3dResource::setShadowColor)
      .meta(PhMeta::Description,
            "What the shadow is tinted towards. Black is the camera's picture "
            "simply darkening.");
}
