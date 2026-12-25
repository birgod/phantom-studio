#include "asset/PhAsset.hpp"

#include "math/PhRandom.hpp"
#include "reflection/PhEnum.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "serialization/PhArchiveFile.hpp"
#include "serialization/PhReflectionArchive.hpp"

namespace {

// The overrides are archives already, not reflected values, so they ride next
// to the reflected fields rather than through them.
constexpr const char *kOverrides = "overrides";
constexpr const char *kSubresourceOverrides = "subresourceOverrides";
// Written only where there is one: most assets have none.
constexpr const char *kOrigin = "origin";

bool hasMembers(const PhArchive &node) {
  return node.isObject() && node.size() > 0;
}

} // namespace

PhAsset PhAsset::load(const std::string &assetPath) {
  PhAsset asset;
  const std::optional<PhArchive> node =
      PhArchiveFile::read(assetPath, PhArchive::Format::TOML);
  if (!node || !node->isObject())
    return asset;
  PhReflectionArchive::load(&asset, PhTypeRegistry::getType<PhAsset>(), *node);
  if (const PhArchive *overrides = node->find(kOverrides))
    asset.overrides = *overrides;
  if (const PhArchive *overrides = node->find(kSubresourceOverrides))
    asset.subresourceOverrides = *overrides;
  if (const PhArchive *origin = node->find(kOrigin))
    PhReflectionArchive::load(
        &asset.origin, PhTypeRegistry::getType<PhAssetOrigin>(), *origin);
  return asset;
}

bool PhAsset::save(const std::string &assetPath) const {
  PhArchive node = PhReflectionArchive::save(
      const_cast<PhAsset *>(this), PhTypeRegistry::getType<PhAsset>());
  if (hasMembers(overrides))
    node[kOverrides] = overrides;
  if (hasMembers(subresourceOverrides))
    node[kSubresourceOverrides] = subresourceOverrides;
  if (!origin.isEmpty())
    node[kOrigin] =
        PhReflectionArchive::save(const_cast<PhAssetOrigin *>(&origin),
                                  PhTypeRegistry::getType<PhAssetOrigin>());
  return PhArchiveFile::write(assetPath, node, PhArchive::Format::TOML);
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
  PhEnum<PhAssetMode>("AssetMode")
      .module("Asset")
      .value("Copy", PhAssetMode::Copy)
      .value("Reference", PhAssetMode::Reference)
      .value("Internal", PhAssetMode::Internal);

  PhType<PhAssetOrigin>("AssetOrigin")
      .module("Asset")
      .constructor<>()
      .property("provider", &PhAssetOrigin::provider)
      .property("id", &PhAssetOrigin::id)
      .property("variant", &PhAssetOrigin::variant)
      .property("url", &PhAssetOrigin::url)
      .property("authors", &PhAssetOrigin::authors)
      .property("license", &PhAssetOrigin::license)
      .property("licenseUrl", &PhAssetOrigin::licenseUrl)
      .property("name", &PhAssetOrigin::name)
      .property("isProtected", &PhAssetOrigin::isProtected)
      .meta(PhMeta::Description,
            "Its licence asks that nobody can take it out of the work it is "
            "used in")
      .property("isNonCommercial", &PhAssetOrigin::isNonCommercial)
      .meta(PhMeta::Description, "Its licence allows no commercial use");

  PhType<PhAsset>("Asset")
      .module("Asset")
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
