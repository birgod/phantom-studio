#include "PhNdiOutputResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhNdiOutputTarget.hpp"

PhNdiOutputResource::PhNdiOutputResource() = default;
PhNdiOutputResource::~PhNdiOutputResource() = default;

std::unique_ptr<PhOutputTarget>
PhNdiOutputResource::createTarget(const PhOutputBinding &binding) {
  (void)binding; // a stream is named, not placed on a screen
  // No runtime here means this asset simply does not come up on this machine.
  // The project keeps the output either way: whether NDI can be sent from this
  // computer is not something the show should be edited around.
  if (!PhNdiOutputTarget::available())
    return nullptr;
  return std::make_unique<PhNdiOutputTarget>(streamName(), _resolution.x(),
                                             _resolution.y());
}

void PhNdiOutputResource::setStreamName(const std::string &name) {
  if (_streamName == name)
    return;
  _streamName = name;
  invalidateTarget();
}

std::string PhNdiOutputResource::streamName() const {
  return _streamName.empty() ? name() : _streamName;
}

void PhNdiOutputResource::setResolution(const PhVector2i &resolution) {
  if (_resolution == resolution)
    return;
  _resolution = resolution;
  invalidateTarget();
}

PH_REGISTRATION {
  PhType<PhNdiOutputResource>("NdiOutputResource")
      .module("NDI")
      .constructor<>()
      .base_class<PhOutputResource>()
      .type_meta(PhMeta::AssetIcon, "share-2")
      .type_meta(PhMeta::AssetColor, "#4fc1ff")
      .property("streamName", &PhNdiOutputResource::streamName,
                &PhNdiOutputResource::setStreamName)
      .property("resolution", &PhNdiOutputResource::resolution,
                &PhNdiOutputResource::setResolution);
}
