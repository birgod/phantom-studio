#include "asset/PhAssetTypeDesc.hpp"

#include <codec/PhCodecs.hpp>
#include <reflection/PhTypeChain.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>

#include <algorithm>
#include <cctype>
#include <mutex>
#include <sstream>
#include <unordered_map>

namespace {

std::mutex g_mutex;
std::unordered_map<std::string, PhAssetTypeDesc> g_cache;
std::unordered_map<std::string, std::string> g_typeByExtension;
bool g_typeByExtensionBuilt = false;

std::vector<std::string> splitWords(const std::string &text) {
  std::vector<std::string> words;
  std::istringstream iss(text);
  for (std::string token; iss >> token;)
    words.push_back(std::move(token));
  return words;
}

bool declaresExtensions(const PhTypeInfo *type) {
  return type->hasMetadata(PhMeta::Extensions) ||
         type->hasMetadata(PhMeta::CodecExtensions);
}

// What `type` itself declares: its literal list plus whatever the codec domain
// it names can open today.
std::vector<std::string> ownExtensions(const PhTypeInfo *type) {
  std::vector<std::string> extensions =
      splitWords(type->getMetadata(PhMeta::Extensions).toString());
  if (type->hasMetadata(PhMeta::CodecExtensions))
    for (std::string &extension : PhCodecExtensions(
             type->getMetadata(PhMeta::CodecExtensions).toString()))
      if (std::ranges::find(extensions, extension) == extensions.end())
        extensions.push_back(std::move(extension));
  return extensions;
}

// Nearest declaration of either key wins as a whole. A subclass that names its
// own formats (an MJCF container) must not also inherit every format its base
// decodes, or two types would claim one extension.
std::vector<std::string> resolvedExtensions(PhTypeInfo *type) {
  std::vector<std::string> extensions;
  PhTypeChain::walk(type, [&](PhTypeInfo *t) {
    if (!declaresExtensions(t))
      return false;
    extensions = ownExtensions(t);
    return true;
  });
  return extensions;
}

PhAssetTypeDesc build(const std::string &typeName) {
  PhAssetTypeDesc desc;
  desc.typeName = typeName;
  desc.kind = typeName;

  PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
  if (!type)
    return desc;

  desc.reflected = true;
  desc.isResource = PhTypeChain::derivesFrom(typeName, "Resource");
  desc.isScene = PhTypeChain::derivesFrom(typeName, "Scene");
  desc.isContainer = PhTypeChain::derivesFrom(typeName, "ResourceContainer");

  desc.kind = PhTypeChain::metadataString(type, PhMeta::AssetKind, typeName);
  desc.group = PhTypeChain::metadataString(type, PhMeta::Category);
  desc.preview = PhTypeChain::metadataString(type, PhMeta::AssetPreview);
  desc.editorSurface = PhTypeChain::metadataString(type, "editor");
  desc.sceneKind = PhTypeChain::metadataString(type, PhMeta::SceneKind);
  desc.icon = PhTypeChain::metadataString(type, PhMeta::AssetIcon);
  desc.color = PhTypeChain::metadataString(type, PhMeta::AssetColor);
  desc.extensions = resolvedExtensions(type);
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

std::string PhAssetTypes::typeForExtension(std::string_view extension) {
  if (extension.starts_with('.'))
    extension.remove_prefix(1);
  std::string key(extension);
  std::ranges::transform(key, key.begin(),
                         [](unsigned char c) { return std::tolower(c); });

  std::lock_guard lock(g_mutex);
  if (!g_typeByExtensionBuilt) {
    // Only what a type declares itself: an undeclaring subclass does not also
    // claim its base's formats.
    if (PhTypeInfo *base = PhTypeRegistry::getTypeByName("Resource"))
      for (PhTypeInfo *type : PhTypeRegistry::getAllDerivedTypes(base))
        if (type && declaresExtensions(type))
          for (const std::string &claimed : ownExtensions(type))
            g_typeByExtension[claimed] = type->getName();
    // Scene files are PhScene assets (loaded by the scene server), not
    // resources.
    g_typeByExtension.emplace("scene", "Scene3d");
    g_typeByExtension.emplace("yml", "Scene3d");
    g_typeByExtensionBuilt = true;
  }
  const auto it = g_typeByExtension.find(key);
  return it != g_typeByExtension.end() ? it->second : std::string{};
}

void PhAssetTypes::invalidate() {
  std::lock_guard lock(g_mutex);
  g_cache.clear();
  g_typeByExtension.clear();
  g_typeByExtensionBuilt = false;
}
