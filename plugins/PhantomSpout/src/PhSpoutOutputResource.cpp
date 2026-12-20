#include "PhSpoutOutputResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhSpoutOutputTarget.hpp"

PhSpoutOutputResource::PhSpoutOutputResource() = default;
PhSpoutOutputResource::~PhSpoutOutputResource() = default;

std::unique_ptr<PhOutputTarget>
PhSpoutOutputResource::createTarget(const PhOutputBinding &binding) {
  (void)binding; // a sender is named, not placed on a screen
  // Where Spout cannot work this asset simply does not come up; the project
  // keeps it either way.
  if (!PhSpoutOutputTarget::available())
    return nullptr;
  return std::make_unique<PhSpoutOutputTarget>(senderName(), _resolution.x(),
                                               _resolution.y());
}

void PhSpoutOutputResource::setSenderName(const std::string &name) {
  if (_senderName == name)
    return;
  _senderName = name;
  invalidateTarget();
}

std::string PhSpoutOutputResource::senderName() const {
  return _senderName.empty() ? name() : _senderName;
}

void PhSpoutOutputResource::setResolution(const PhVector2i &resolution) {
  if (_resolution == resolution)
    return;
  _resolution = resolution;
  invalidateTarget();
}

PH_REGISTRATION {
  PhType<PhSpoutOutputResource>("SpoutOutputResource")
      .module("Spout")
      .constructor<>()
      .base_class<PhOutputResource>()
      .type_meta(PhMeta::AssetIcon, "share-2")
      .type_meta(PhMeta::AssetColor, "#c586c0")
      .property("senderName", &PhSpoutOutputResource::senderName,
                &PhSpoutOutputResource::setSenderName)
      .property("resolution", &PhSpoutOutputResource::resolution,
                &PhSpoutOutputResource::setResolution);
}
