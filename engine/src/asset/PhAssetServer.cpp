#include "PhAssetServer.hpp"
#include <PhFile.hpp>
#include <PhFilePath.hpp>
#include <PhImageTexture.hpp>
#include <PhResourceServer.hpp>
#include <PhSceneContainer3d.hpp>
#include <PhTexture.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>
#include <algorithm>
#include <filesystem>
#include <ranges>

namespace fs = std::filesystem;

namespace {

std::string canonicalPath(const std::string &path) {
  const std::string resolved = PhFile::resolvePath(path);
  try {
    return fs::canonical(resolved).string();
  } catch (...) {
    return resolved;
  }
}

bool isPathInside(const fs::path &path, const fs::path &root,
                  fs::path &relativePath) {
  std::error_code ec;
  relativePath = fs::relative(path, root, ec);
  if (ec || relativePath.empty() || !relativePath.is_relative())
    return false;
  for (const auto &part : relativePath)
    if (part == "..")
      return false;
  return true;
}

bool isSceneType(const std::string &typeName) {
  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeName);
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("PhScene");
  return ti && base && PhTypeRegistry::isDerivedFrom(ti, base);
}

const std::unordered_map<std::string, std::string> kExtensionTypes = {
    {"glb", "scene3d"},    {"gltf", "scene3d"}, {"fbx", "scene3d"},
    {"obj", "scene3d"},    {"png", "texture"},  {"jpg", "texture"},
    {"jpeg", "texture"},   {"bmp", "texture"},  {"tga", "texture"},
    {"wav", "audio"},      {"mp3", "audio"},    {"ogg", "audio"},
    {"scene", "scene"},    {"yml", "scene"},    {"spv", "shader"},
    {"phmat", "material"},
};

} // namespace

bool PhAssetServer::initialize() { return true; }

void PhAssetServer::finalize() {
  _idToPath.clear();
  _byPath.clear();
}

bool PhAssetServer::registerAsset(PhAsset asset,
                                  const std::string &canonicalPath) {
  if (!asset.isValid())
    return false;
  auto it = _byPath.find(canonicalPath);
  if (it != _byPath.end())
    _idToPath.erase(it->second.id);
  _idToPath[asset.id] = canonicalPath;
  _byPath[canonicalPath] = std::move(asset);
  return true;
}

bool PhAssetServer::loadAsset(const std::string &assetPath) {
  std::string canonical = canonicalPath(assetPath);

  PhAsset asset = PhAsset::load(canonical);
  if (!asset.isValid())
    return false;
  return registerAsset(std::move(asset), canonical);
}

int PhAssetServer::scanDirectory(const std::string &rootPath) {
  if (!fs::exists(rootPath))
    return 0;
  int count = 0;
  for (const auto &entry : fs::recursive_directory_iterator(rootPath)) {
    if (entry.is_regular_file() && entry.path().extension() == ".asset")
      if (loadAsset(entry.path().string()))
        ++count;
  }
  return count;
}

void PhAssetServer::unloadAsset(const std::string &assetPath) {
  std::string canonical = canonicalPath(assetPath);
  auto it = _byPath.find(canonical);
  if (it == _byPath.end())
    return;
  _idToPath.erase(it->second.id);
  _byPath.erase(it);
}

const PhAsset *PhAssetServer::getById(const std::string &id) const {
  auto it = _idToPath.find(id);
  if (it == _idToPath.end())
    return nullptr;
  auto jt = _byPath.find(it->second);
  return jt != _byPath.end() ? &jt->second : nullptr;
}

const PhAsset *PhAssetServer::getByPath(const std::string &assetPath) const {
  std::string canonical = canonicalPath(assetPath);
  auto it = _byPath.find(canonical);
  return it != _byPath.end() ? &it->second : nullptr;
}

std::vector<const PhAsset *>
PhAssetServer::getAssetsInDirectory(const std::string &dirPath) const {
  std::string canonical = canonicalPath(dirPath);
  std::vector<const PhAsset *> result;
  for (const auto &[path, asset] : _byPath)
    if (fs::path(path).parent_path().string() == canonical)
      result.push_back(&asset);
  return result;
}

std::vector<const PhAsset *> PhAssetServer::allAssets() const {
  std::vector<const PhAsset *> result;
  result.reserve(_byPath.size());
  for (const auto &[path, asset] : _byPath)
    result.push_back(&asset);
  return result;
}

bool PhAssetServer::importAsReference(const std::string &sourcePath,
                                      const std::string &assetDir) {
  fs::path src(PhFile::resolvePath(sourcePath));
  if (!PhFile::exists(sourcePath) || PhFile::isDirectory(sourcePath))
    return false;

  const std::string ext = src.extension().string().substr(1); // strip '.'
  const std::string stem = src.stem().string();
  const fs::path refPath =
      fs::path(PhFile::resolvePath(assetDir)) / (stem + ".ref");
  const fs::path assetPath =
      fs::path(PhFile::resolvePath(assetDir)) / (stem + ".asset");

  // Write .ref YAML: records where the external source lives
  PhFile refFile(refPath.string());
  if (!refFile.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  if (!refFile.write("source: " + fs::absolute(src).string() + "\n"))
    return false;

  PhAsset asset;
  asset.id = PhAsset::generateId();
  asset.typeName = typeForExtension(ext);
  asset.mode = "reference";
  asset.source = makeAssetSourcePath(refPath.string());
  asset.originalName = src.filename().string();

  if (!asset.save(assetPath.string()))
    return false;
  return loadAsset(assetPath.string());
}

bool PhAssetServer::importAsCopy(const std::string &sourcePath,
                                 const std::string &assetDir) {
  fs::path src(PhFile::resolvePath(sourcePath));
  if (!PhFile::exists(sourcePath) || PhFile::isDirectory(sourcePath))
    return false;

  const std::string ext = src.extension().string(); // includes '.'
  const fs::path dataFilePath =
      fs::path(PhFile::resolvePath(assetDir)) / src.filename();

  std::error_code ec;
  if (!fs::equivalent(src, dataFilePath, ec) || ec)
    if (!PhFile::copy(src.string(), dataFilePath.string()))
      return false;

  const std::string stem = src.stem().string();
  const fs::path assetPath = fs::path(assetDir) / (stem + ".asset");

  PhAsset asset;
  asset.id = PhAsset::generateId();
  asset.typeName = typeForExtension(ext.empty() ? ext : ext.substr(1));
  asset.mode = "copy";
  asset.source = makeAssetSourcePath(dataFilePath.string());
  asset.originalName = src.filename().string();

  if (!asset.save(assetPath.string()))
    return false;
  return loadAsset(assetPath.string());
}

bool PhAssetServer::createAsset(const std::string &typeName,
                                const std::string &assetPath) {
  PhAsset asset;
  asset.id = PhAsset::generateId();
  asset.typeName = typeName;
  asset.mode = "internal";
  const fs::path resolvedAssetPath = PhFile::resolvePath(assetPath);
  asset.originalName = resolvedAssetPath.filename().string();

  if (isSceneType(typeName)) {
    const auto dataPath =
        fs::path(resolvedAssetPath).replace_extension(".scene");
    asset.source = makeAssetSourcePath(dataPath.string());
    PhFile file(dataPath.string());
    if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
      return false;
    if (!file.write("{}"))
      return false;
  } else {
    asset.source = makeAssetSourcePath(assetPath);
  }

  if (!asset.save(assetPath))
    return false;
  return loadAsset(assetPath);
}

std::string PhAssetServer::resolveSource(const PhAsset &asset) {
  if (asset.mode != "reference")
    return PhFile::resolvePath(asset.source);
  if (asset.source.size() < 4)
    return PhFile::resolvePath(asset.source);
  const std::string refPath = PhFile::resolvePath(asset.source);
  if (refPath.substr(refPath.size() - 4) != ".ref")
    return refPath;
  PhFile file(refPath);
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return refPath;
  const std::string contents = file.readAll();
  std::string_view sv(contents);
  constexpr std::string_view key = "source:";
  while (!sv.empty()) {
    auto nl = sv.find('\n');
    std::string_view line = sv.substr(0, nl);
    if (line.starts_with(key)) {
      std::string_view val = line.substr(key.size());
      auto first = val.find_first_not_of(" \t");
      if (first != std::string_view::npos)
        return PhFile::resolvePath(std::string(val.substr(first)));
    }
    if (nl == std::string_view::npos)
      break;
    sv = sv.substr(nl + 1);
  }
  return refPath;
}

void PhAssetServer::preloadAll(PhResourceServer *rs) {
  if (!rs)
    return;
  for (const auto *asset : allAssets()) {
    if (!asset || !asset->isValid())
      continue;
    if (isSceneType(asset->typeName))
      continue;
    // "scene3d" / "scene" are friendly names not found by isSceneType — skip
    if (asset->typeName == "scene3d" || asset->typeName == "scene")
      continue;
    const std::string &id = asset->id;
    if (rs->isCreated(id))
      continue;

    if (asset->typeName == "texture") {
      const std::string source = resolveSource(*asset);
      rs->createAsyncInternal(id, [source]() -> std::shared_ptr<PhResource> {
        auto tex = std::make_shared<PhImageTexture>();
        tex->setSourcePath(source);
        return tex;
      });
    } else {
      PhTypeInfo *ti = PhTypeRegistry::getTypeByName(asset->typeName);
      PhTypeInfo *base = PhTypeRegistry::getTypeByName("PhResource");
      if (!ti || !base || !PhTypeRegistry::isDerivedFrom(ti, base) ||
          ti->isAbstract() || ti->getConstructorCount() == 0)
        continue;
      PhVariant created = ti->create();
      auto voidPtr = created.getObjectRef();
      if (!voidPtr)
        continue;
      auto resourcePtr = std::static_pointer_cast<PhResource>(voidPtr);
      rs->createAsyncInternal(id,
                              [resourcePtr]() -> std::shared_ptr<PhResource> {
                                return resourcePtr;
                              });
    }
  }
}

bool PhAssetServer::openAsset(const std::string &assetPath,
                              PhResourceServer *rs) {
  if (!rs)
    return false;
  const PhAsset *asset = getByPath(assetPath);
  if (!asset || !asset->isValid())
    return false;

  const std::string &id = asset->id;
  const std::string source = resolveSource(*asset);
  if (asset->typeName == "scene3d") {
    auto sceneContainer = rs->create<PhSceneContainer3d>(id);
    if (sceneContainer && !sceneContainer->isLoaded())
      sceneContainer->loadFromFile(source);
  } else if (asset->typeName == "texture") {
    const std::string source = resolveSource(*asset);
    rs->createInternal(id, [source]() -> std::shared_ptr<PhResource> {
      auto tex = std::make_shared<PhImageTexture>();
      tex->setSourcePath(source);
      return tex;
    });
  } else {
    // Generic fallback: create any PhResource-derived type via reflection
    PhTypeInfo *ti = PhTypeRegistry::getTypeByName(asset->typeName);
    PhTypeInfo *base = PhTypeRegistry::getTypeByName("PhResource");
    if (ti && base && PhTypeRegistry::isDerivedFrom(ti, base) &&
        !ti->isAbstract() && ti->getConstructorCount() > 0) {
      PhVariant created = ti->create();
      auto voidPtr = created.getObjectRef();
      if (voidPtr) {
        auto resourcePtr = std::static_pointer_cast<PhResource>(voidPtr);
        rs->createInternal(id, [resourcePtr]() -> std::shared_ptr<PhResource> {
          return resourcePtr;
        });
      }
    }
  }
  return true;
}

bool PhAssetServer::openAssetById(const std::string &id, PhResourceServer *rs) {
  auto it = _idToPath.find(id);
  if (it == _idToPath.end())
    return false;
  return openAsset(it->second, rs);
}

std::string PhAssetServer::typeForExtension(const std::string &ext) {
  auto it = kExtensionTypes.find(ext);
  return it != kExtensionTypes.end() ? it->second : "file";
}

std::string PhAssetServer::makeAssetSourcePath(const std::string &path) {
  const fs::path resolvedPath = PhFile::resolvePath(path);
  const fs::path absolutePath = fs::absolute(resolvedPath).lexically_normal();
  const fs::path assetsRoot =
      fs::absolute(PhFilePath::assetsRoot()).lexically_normal();

  fs::path relativePath;
  if (isPathInside(absolutePath, assetsRoot, relativePath)) {
    if (relativePath == ".")
      return std::string(PhFilePath::AssetsPrefix);
    return std::string(PhFilePath::AssetsPrefix) +
           relativePath.generic_string();
  }

  return absolutePath.string();
}

std::vector<std::string> PhAssetServer::availableAssetTypes() const {
  std::vector<std::string> result;
  for (const char *baseName : {"PhResource", "PhScene"}) {
    PhTypeInfo *base = PhTypeRegistry::getTypeByName(baseName);
    if (!base)
      continue;
    for (PhTypeInfo *ti : PhTypeRegistry::getAllDerivedTypes(base)) {
      if (!ti->isAbstract() && ti->getConstructorCount() > 0)
        result.push_back(ti->getName());
    }
  }
  std::ranges::sort(result);
  result.erase(std::ranges::unique(result).begin(), result.end());
  return result;
}
