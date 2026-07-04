#include "PhAsset.hpp"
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

PH_REGISTRATION {
  PhType<PhAsset>("PhAsset")
      .constructor<>()
      .property("id", &PhAsset::id)
      .property("type", &PhAsset::typeName)
      .property("mode", &PhAsset::mode)
      .property("source", &PhAsset::source)
      .property("originalName", &PhAsset::originalName)
      .method("isValid", &PhAsset::isValid);
}
