#include "PhAsset.hpp"
#include "PhEnum.hpp"
#include "PhRandom.hpp"
#include "PhReflection.hpp"
#include "PhSerializer.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

PhAsset PhAsset::load(const std::string &assetPath) {
  PhAsset asset;
  PhSerializer::loadFromFile(&asset, PhTypeRegistry::getType<PhAsset>(),
                             assetPath, PhSerializer::Format::TOML);
  return asset;
}

bool PhAsset::save(const std::string &assetPath) const {
  return PhSerializer::saveToFile(const_cast<PhAsset *>(this),
                                  PhTypeRegistry::getType<PhAsset>(), assetPath,
                                  PhSerializer::Format::TOML);
}

std::string PhAsset::generateId() { return PhRandom::randId(); }

namespace PhSubAsset {

bool isSubAsset(std::string_view id) {
  return id.find(Separator) != std::string_view::npos;
}

std::string makeId(std::string_view ownerId, std::string_view localId) {
  if (localId.empty())
    return std::string(ownerId);
  return std::string(ownerId) + Separator + std::string(localId);
}

std::string ownerOf(std::string_view id) {
  return std::string(id.substr(0, id.find(Separator)));
}

std::string localOf(std::string_view id) {
  const auto pos = id.find(Separator);
  return pos == std::string_view::npos ? std::string{}
                                       : std::string(id.substr(pos + 1));
}

} // namespace PhSubAsset

PH_REGISTRATION {
  PhEnum<PhAssetMode>("PhAssetMode")
      .module("Phantom.Asset")
      .value("Copy", PhAssetMode::Copy)
      .value("Reference", PhAssetMode::Reference)
      .value("Internal", PhAssetMode::Internal);

  PhType<PhAsset>("PhAsset")
      .module("Phantom.Asset")
      .constructor<>()
      .property("id", &PhAsset::id)
      .property("type", &PhAsset::typeName)
      .property("mode", &PhAsset::mode)
      .property("source", &PhAsset::source)
      .property("originalName", &PhAsset::originalName)
      .property("importer", &PhAsset::importer)
      .property("importOptions", &PhAsset::importOptions)
      .method("isValid", &PhAsset::isValid)
      .method("ownsSource", &PhAsset::ownsSource);
}
