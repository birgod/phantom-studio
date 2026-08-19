#include "PhOutputResource.hpp"
#include "PhAssetServer.hpp"
#include "PhReflection.hpp"

struct PhOutputResource::Impl {
  std::string audioBus;
};

PhOutputResource::PhOutputResource() : _impl(std::make_unique<Impl>()) {}
PhOutputResource::~PhOutputResource() = default;

void PhOutputResource::setAudioBus(const std::string &bus) {
  if (_impl->audioBus == bus)
    return;
  _impl->audioBus = bus;
  invalidateTarget();
}

const std::string &PhOutputResource::getAudioBus() const {
  return _impl->audioBus;
}

bool PhOutputResource::loadSource(const std::string &path) {
  return PhAssetServer::loadInstanceData(this, getTypeInfo(), path);
}

void PhOutputResource::invalidateTarget() { incrementVersion(); }

PH_REGISTRATION {
  PhType<PhOutputResource>("OutputResource")
      .module("Resource")
      .base_class<PhResource>()
      .type_meta(PhMeta::Category, "Output")
      .type_meta(PhMeta::AssetIcon, "device-tv")
      .type_meta(PhMeta::AssetColor, "#c586c0")
      .property("audioBus", &PhOutputResource::getAudioBus,
                &PhOutputResource::setAudioBus)
      .meta(PhMeta::Description,
            "Which mix this device carries. Empty means the master mix.")
      // Reflected so anything can ask a device kind what it is without knowing
      // the class: the settings page shows a screen picker for one and a
      // device-name field for the other, and reflection is how it tells them
      // apart without a list of type names to keep in step.
      .readonly_property("occupiesDisplay", &PhOutputResource::occupiesDisplay)
      .meta(PhMeta::Description, "Whether this device takes over a screen.")
      .meta(PhMeta::EditorVisible, false);
}
