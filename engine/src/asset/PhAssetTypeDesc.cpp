#include "PhAssetTypeDesc.hpp"

#include <PhTypeChain.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <mutex>
#include <sstream>
#include <unordered_map>

namespace {

std::mutex g_mutex;
std::unordered_map<std::string, PhAssetTypeDesc> g_cache;

std::vector<std::string> splitWords(const std::string &text) {
  std::vector<std::string> words;
  std::istringstream iss(text);
  for (std::string token; iss >> token;)
    words.push_back(std::move(token));
  return words;
}

PhAssetTypeDesc build(const std::string &typeName) {
  PhAssetTypeDesc desc;
  desc.typeName = typeName;
  desc.kind = typeName;

  PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
  if (!type)
    return desc;

  desc.reflected = true;
  desc.isResource = PhTypeChain::derivesFrom(typeName, "PhResource");
  desc.isScene = PhTypeChain::derivesFrom(typeName, "PhScene");
  desc.isContainer = PhTypeChain::derivesFrom(typeName, "PhResourceContainer");

  desc.kind = PhTypeChain::metadataString(type, PhMeta::AssetKind, typeName);
  desc.group = PhTypeChain::metadataString(type, PhMeta::Category);
  desc.preview = PhTypeChain::metadataString(type, PhMeta::AssetPreview);
  desc.editorSurface = PhTypeChain::metadataString(type, "editor");
  desc.sceneKind = PhTypeChain::metadataString(type, PhMeta::SceneKind);
  desc.icon = PhTypeChain::metadataString(type, PhMeta::AssetIcon);
  desc.color = PhTypeChain::metadataString(type, PhMeta::AssetColor);
  desc.extensions =
      splitWords(PhTypeChain::metadataString(type, PhMeta::Extensions));
  desc.preload = PhTypeChain::metadataBool(type, PhMeta::Preload, true);

  // A file-backed type comes in through import, not through the New menu,
  // unless it explicitly opts into internal authoring. Mirrors
  // PhAssetServer::availableAssetTypes().
  const bool internalCreatable =
      PhTypeChain::metadataBool(type, PhMeta::Creatable, false);
  desc.creatable = !type->isAbstract() && type->getConstructorCount() > 0 &&
                   (desc.extensions.empty() || internalCreatable);

  return desc;
}

} // namespace

const PhAssetTypeDesc &PhAssetTypes::describe(const std::string &typeName) {
  std::lock_guard lock(g_mutex);
  auto it = g_cache.find(typeName);
  if (it == g_cache.end())
    it = g_cache.emplace(typeName, build(typeName)).first;
  return it->second;
}

const PhAssetTypeDesc &PhAssetTypes::describe(const PhAsset &asset) {
  return describe(asset.typeName);
}

void PhAssetTypes::invalidate() {
  std::lock_guard lock(g_mutex);
  g_cache.clear();
}
