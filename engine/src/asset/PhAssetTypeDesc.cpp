#include "asset/PhAssetTypeDesc.hpp"

#include <codec/PhCodecs.hpp>
#include <reflection/PhMethodInfo.hpp>
#include <reflection/PhTypeChain.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <mutex>
#include <sstream>
#include <unordered_map>

namespace {

std::mutex g_mutex;
std::unordered_map<std::string, PhAssetTypeDesc> g_cache;
// Every type claiming an extension, in the order found.
std::unordered_map<std::string, std::vector<std::string>> g_typeByExtension;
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

namespace {

// The types claiming an extension (leading dot and case tolerated).
std::vector<std::string> claimants(std::string_view extension) {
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
          for (const std::string &claimed : ownExtensions(type)) {
            auto &list = g_typeByExtension[claimed];
            if (std::ranges::find(list, type->getName()) == list.end())
              list.push_back(type->getName());
          }
    // Scene files are PhScene assets (loaded by the scene server), not
    // resources.
    g_typeByExtension.emplace("scene", std::vector<std::string>{"Scene3d"});
    g_typeByExtension.emplace("yml", std::vector<std::string>{"Scene3d"});
    g_typeByExtensionBuilt = true;
  }
  const auto it = g_typeByExtension.find(key);
  return it != g_typeByExtension.end() ? it->second
                                       : std::vector<std::string>{};
}

bool asksOfFiles(const std::string &typeName) {
  const PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
  return type && type->hasMetadata(PhMeta::ClaimsFile);
}

} // namespace

std::string PhAssetTypes::typeForExtension(std::string_view extension) {
  const std::vector<std::string> types = claimants(extension);
  for (const std::string &type : types)
    if (!asksOfFiles(type))
      return type;
  return types.empty() ? std::string{} : types.front();
}

std::string PhAssetTypes::typeForFile(const std::string &path) {
  const std::string extension =
      std::filesystem::path(path).extension().string();
  for (const std::string &name : claimants(extension)) {
    PhTypeInfo *type = PhTypeRegistry::getTypeByName(name);
    if (!type || !type->hasMetadata(PhMeta::ClaimsFile))
      continue;
    PhMethodInfo *method =
        type->getMethod(type->getMetadata(PhMeta::ClaimsFile).toString());
    if (!method || !method->isStatic())
      continue;
    const PhVariant argument(path);
    const PhInvokeResult said = method->tryCall(nullptr, {&argument, 1});
    if (said.success && said.value.toBool())
      return name;
  }
  return typeForExtension(extension);
}

void PhAssetTypes::invalidate() {
  std::lock_guard lock(g_mutex);
  g_cache.clear();
  g_typeByExtension.clear();
  g_typeByExtensionBuilt = false;
}
