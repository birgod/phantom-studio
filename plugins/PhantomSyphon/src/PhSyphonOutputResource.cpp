#include "PhSyphonOutputResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhSyphonOutputTarget.hpp"

PhSyphonOutputResource::PhSyphonOutputResource() = default;
PhSyphonOutputResource::~PhSyphonOutputResource() = default;

std::unique_ptr<PhOutputTarget>
PhSyphonOutputResource::createTarget(const PhOutputBinding &binding) {
  (void)binding; // a server is named, not placed on a screen
  // Where Syphon cannot work this asset simply does not come up; the project
  // keeps it either way.
  if (!PhSyphonOutputTarget::available())
    return nullptr;
  return std::make_unique<PhSyphonOutputTarget>(serverName(), _resolution.x(),
                                                _resolution.y());
}

void PhSyphonOutputResource::setServerName(const std::string &name) {
  if (_serverName == name)
    return;
  _serverName = name;
  invalidateTarget();
}

std::string PhSyphonOutputResource::serverName() const {
  return _serverName.empty() ? name() : _serverName;
}

void PhSyphonOutputResource::setResolution(const PhVector2i &resolution) {
  if (_resolution == resolution)
    return;
  _resolution = resolution;
  invalidateTarget();
}

PH_REGISTRATION {
  PhType<PhSyphonOutputResource>("SyphonOutputResource")
      .module("Syphon")
      .constructor<>()
      .base_class<PhOutputResource>()
      .type_meta(PhMeta::AssetIcon, "share-2")
      .type_meta(PhMeta::AssetColor, "#c586c0")
      .property("serverName", &PhSyphonOutputResource::serverName,
                &PhSyphonOutputResource::setServerName)
      .property("resolution", &PhSyphonOutputResource::resolution,
                &PhSyphonOutputResource::setResolution);
}
