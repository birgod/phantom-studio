#include "asset/PhAssetTypeDesc.hpp"

#include <asset/PhAssetMeta.hpp>
#include <codec/PhCodecs.hpp>
#include <reflection/PhMeta.hpp>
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
  return type->states(PhMeta::Extensions) ||
         type->states(PhMeta::CodecExtensions);
}

// What `type` itself declares: its literal list plus whatever the codec domain
// it names can open today.
std::vector<std::string> ownExtensions(const PhTypeInfo *type) {
  std::vector<std::string> extensions =
      splitWords(type->meta(PhMeta::Extensions));
  if (!type->meta(PhMeta::CodecExtensions).empty())
    for (std::string &extension :
         PhCodecExtensions(type->meta(PhMeta::CodecExtensions)))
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

  PhTypeInfo *type = PhTypeRegistry::findType(typeName);
  if (!type)
    return desc;

  desc.reflected = true;
  desc.isResource = PhTypeChain::derivesFrom(typeName, "Resource");
  desc.isScene = PhTypeChain::derivesFrom(typeName, "Scene");
  desc.isContainer = PhTypeChain::derivesFrom(typeName, "ResourceContainer");

  if (std::string kind = type->inheritedMeta(PhMeta::AssetKind); !kind.empty())
    desc.kind = std::move(kind);
  desc.group = type->inheritedMeta(PhMeta::Category);
  desc.preview = type->inheritedMeta(PhMeta::AssetPreview);
  desc.editorSurface = type->inheritedMeta(PhMeta::AssetEditor);
  desc.sceneKind = type->inheritedMeta(PhMeta::SceneKind);
  desc.icon = type->inheritedMeta(PhMeta::AssetIcon);
  desc.color = type->inheritedMeta(PhMeta::AssetColor);
  desc.extensions = resolvedExtensions(type);
  desc.preload = type->inheritedMeta(PhMeta::Preload);

  // A file-backed type comes in through import, not through the New menu,
  // unless it explicitly opts into internal authoring. Mirrors
  // PhAssetServer::availableAssetTypes().
  const bool internalCreatable = type->inheritedMeta(PhMeta::Creatable);
  desc.creatable = !type->isAbstract() && type->constructorCount() > 0 &&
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
    if (PhTypeInfo *base = PhTypeRegistry::findType("Resource"))
      for (PhTypeInfo *type : PhTypeRegistry::getAllDerivedTypes(base))
        if (type && declaresExtensions(type))
          for (const std::string &claimed : ownExtensions(type)) {
            auto &list = g_typeByExtension[claimed];
            if (std::ranges::find(list, type->name()) == list.end())
              list.push_back(type->name());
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
  const PhTypeInfo *type = PhTypeRegistry::findType(typeName);
  return type && !type->meta(PhMeta::ClaimsFile).empty();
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
    PhTypeInfo *type = PhTypeRegistry::findType(name);
    if (!type || type->meta(PhMeta::ClaimsFile).empty())
      continue;
    PhMethodInfo *method = type->findMethod(type->meta(PhMeta::ClaimsFile));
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
