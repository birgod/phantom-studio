#include "PhDeckLinkOutputResource.hpp"
#include "PhDeckLinkOutputTarget.hpp"
#include <PhReflection.hpp>

PhDeckLinkOutputResource::PhDeckLinkOutputResource() = default;
PhDeckLinkOutputResource::~PhDeckLinkOutputResource() = default;

std::unique_ptr<PhOutputTarget>
PhDeckLinkOutputResource::createTarget(const PhOutputBinding &binding) {
  // The card comes from the machine, the signal from the project.
  return std::make_unique<PhDeckLinkOutputTarget>(
      binding.deviceId, _resolution.x(), _resolution.y());
}

void PhDeckLinkOutputResource::setResolution(const PhVector2i &resolution) {
  if (_resolution == resolution)
    return;
  _resolution = resolution;
  invalidateTarget();
}

PH_REGISTRATION {
  PhType<PhDeckLinkOutputResource>("DeckLinkOutputResource")
      .module("DeckLink")
      .constructor<>()
      .base_class<PhOutputResource>()
      .type_meta(PhMeta::AssetIcon, "device-tv-old")
      .type_meta(PhMeta::AssetColor, "#e0a020")
      .property("resolution", &PhDeckLinkOutputResource::getResolution,
                &PhDeckLinkOutputResource::setResolution);
}
