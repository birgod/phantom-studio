#include "PhAssetServer.hpp"
#include <PhArchive.hpp>
#include <PhEngine.hpp>
#include <PhFile.hpp>
#include <PhFilePath.hpp>
#include <PhImageTextureResource.hpp>
#include <PhObject.hpp>
#include <PhReflection.hpp>
#include <PhReflectionArchive.hpp>
#include <PhResource.hpp>
#include <PhResourceContainer.hpp>
#include <PhResourceServer.hpp>
#include <PhSceneContainer3dResource.hpp>
#include <PhTextureResource.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>
#include <algorithm>
#include <filesystem>
#include <ranges>
#include <sstream>

namespace fs = std::filesystem;

namespace {

std::string pathString(const fs::path &path) {
  return PhFilePath::toUtf8(path);
}

std::string genericPathString(const fs::path &path) {
  const auto generic = path.generic_u8string();
#if defined(__cpp_char8_t)
  return std::string(reinterpret_cast<const char *>(generic.data()),
                     generic.size());
#else
  return std::string(generic.begin(), generic.end());
#endif
}

fs::path pathFromString(const std::string &path) {
  return PhFilePath::fromUtf8(path);
}

std::string canonicalPath(const std::string &path) {
  const fs::path resolved = PhFilePath::resolve(path);
  try {
    return pathString(fs::canonical(resolved));
  } catch (...) {
    return pathString(resolved);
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

std::string canonicalAssetTypeName(const std::string &typeName) {
  if (PhTypeRegistry::getTypeByName(typeName))
    return typeName;
  if (typeName.ends_with("Resource"))
    return typeName;

  const std::string candidate = typeName + "Resource";
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(candidate);
  PhTypeInfo *resourceBase = PhTypeRegistry::getTypeByName("PhResource");
  if (type && resourceBase &&
      (type == resourceBase ||
       PhTypeRegistry::isDerivedFrom(type, resourceBase)))
    return candidate;

  return typeName;
}

// Resolver backed by the resource/asset servers: refType ids are reconnected to
// live resources, opening the referenced asset on demand if not yet loaded.
PhArchiveRefResolver engineRefResolver() {
  PhArchiveRefResolver r;
  r.idOf = [](const PhVariant &v) -> std::string {
    if (auto sp = v.getObjectRef())
      return std::static_pointer_cast<PhObject>(sp)->getId();
    return {};
  };
  r.resolve = [](const std::string &id, PhTypeInfo *type) -> PhVariant {
    if (id.empty())
      return {};
    auto *rs = PhEngine::getInstance().getSubsystem<PhResourceServer>();
    auto *as = PhEngine::getInstance().getSubsystem<PhAssetServer>();
    if (!rs)
      return {};
    auto obj = rs->getById(id);
    if (!obj && as) {
      as->openAssetById(id, rs);
      obj = rs->getById(id);
    }
    if (!obj)
      return {};
    return PhVariant::fromSharedPtr(std::static_pointer_cast<void>(obj),
                                    type ? &type->getTypeInfo()
                                         : &typeid(void));
  };
  return r;
}

// Extension -> reflected resource type name, derived once from each resource
// type's type_meta("extensions"). Adding a format = adding meta to its type;
// the AssetServer needs no edits.
const std::unordered_map<std::string, std::string> &extensionTypeMap() {
  static const std::unordered_map<std::string, std::string> map = [] {
    std::unordered_map<std::string, std::string> m;
    if (PhTypeInfo *base = PhTypeRegistry::getTypeByName("PhResource"))
      for (PhTypeInfo *ti : PhTypeRegistry::getAllDerivedTypes(base)) {
        PhVariant ext = ti->getMetadata("extensions");
        if (!ext.isValid())
          continue;
        std::istringstream iss(ext.toString());
        for (std::string token; iss >> token;)
          m[token] = ti->getName();
      }
    // Scene files are PhScene assets (loaded by the scene server), not
    // resources.
    m.emplace("scene", "PhScene3d");
    m.emplace("yml", "PhScene3d");
    return m;
  }();
  return map;
}

// Generic source-backed resource factory: instantiate the reflected type and
// hand it its source path. Shared by openAsset / preloadAll — no per-type code.
bool isSourceBackedResource(PhTypeInfo *ti) {
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("PhResource");
  return ti && base && PhTypeRegistry::isDerivedFrom(ti, base) &&
         !ti->isAbstract() && ti->getConstructorCount() > 0;
}

std::shared_ptr<PhResource> makeResource(PhTypeInfo *ti,
                                         const std::string &source) {
  PhVariant created = ti->create();
  auto res = std::static_pointer_cast<PhResource>(created.getObjectRef());
  if (res) {
    res->loadSource(source);
    // Give it the source base name (matches the asset's originalName) so it
    // shows a readable name everywhere instead of falling back to its id.
    if (res->getName().empty())
      res->setName(pathString(pathFromString(source).stem()));
  }
  return res;
}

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
  asset.typeName = canonicalAssetTypeName(asset.typeName);
  return registerAsset(std::move(asset), canonical);
}

int PhAssetServer::scanDirectory(const std::string &rootPath) {
  if (!fs::exists(rootPath))
    return 0;
  int count = 0;
  for (const auto &entry : fs::recursive_directory_iterator(rootPath)) {
    if (entry.is_regular_file() && entry.path().extension() == ".asset")
      if (loadAsset(pathString(entry.path())))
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

PhAsset PhAssetServer::assetById(const std::string &id) const {
  if (const PhAsset *asset = getById(id))
    return *asset;
  return {};
}

PhAsset PhAssetServer::assetByPath(const std::string &assetPath) const {
  if (const PhAsset *asset = getByPath(assetPath))
    return *asset;
  return {};
}

std::vector<const PhAsset *>
PhAssetServer::getAssetsInDirectory(const std::string &dirPath) const {
  std::string canonical = canonicalPath(dirPath);
  std::vector<const PhAsset *> result;
  for (const auto &[path, asset] : _byPath)
    if (pathString(pathFromString(path).parent_path()) == canonical)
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

std::vector<std::string> PhAssetServer::assetPaths() const {
  std::vector<std::string> result;
  result.reserve(_byPath.size());
  for (const auto &[path, _] : _byPath)
    result.push_back(path);
  std::ranges::sort(result);
  return result;
}

std::vector<std::string>
PhAssetServer::assetPathsOfType(const std::string &typeName) const {
  const std::string canonicalType = canonicalAssetTypeName(typeName);
  PhTypeInfo *base = PhTypeRegistry::getTypeByName(canonicalType);
  std::vector<std::string> result;
  for (const auto &[path, asset] : _byPath) {
    if (asset.typeName == canonicalType) {
      result.push_back(path);
    } else if (base) {
      PhTypeInfo *ti = PhTypeRegistry::getTypeByName(asset.typeName);
      if (ti && ti->isDerivedFrom(base))
        result.push_back(path);
    }
  }
  return result;
}

bool PhAssetServer::importAsReference(const std::string &sourcePath,
                                      const std::string &assetDir) {
  fs::path src = PhFilePath::resolve(sourcePath);
  if (!PhFile::exists(sourcePath) || PhFile::isDirectory(sourcePath))
    return false;

  const std::string ext = pathString(src.extension()).substr(1); // strip '.'
  const std::string stem = pathString(src.stem());
  const fs::path refPath =
      PhFilePath::resolve(assetDir) / PhFilePath::fromUtf8(stem + ".ref");
  const fs::path assetPath =
      PhFilePath::resolve(assetDir) / PhFilePath::fromUtf8(stem + ".asset");

  // Write .ref YAML: records where the external source lives
  PhFile refFile(pathString(refPath));
  if (!refFile.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  if (!refFile.write("source: " + pathString(fs::absolute(src)) + "\n"))
    return false;

  PhAsset asset;
  asset.id = PhAsset::generateId();
  asset.typeName = typeForExtension(ext);
  asset.mode = "reference";
  asset.source = makeAssetSourcePath(pathString(refPath));
  asset.originalName =
      pathString(src.stem()); // base name; extension is in source

  if (!asset.save(pathString(assetPath)))
    return false;
  return loadAsset(pathString(assetPath));
}

bool PhAssetServer::importAsCopy(const std::string &sourcePath,
                                 const std::string &assetDir) {
  fs::path src = PhFilePath::resolve(sourcePath);
  if (!PhFile::exists(sourcePath) || PhFile::isDirectory(sourcePath))
    return false;

  const std::string ext = pathString(src.extension()); // includes '.'
  const fs::path dataFilePath = PhFilePath::resolve(assetDir) / src.filename();

  std::error_code ec;
  if (!fs::equivalent(src, dataFilePath, ec) || ec)
    if (!PhFile::copy(pathString(src), pathString(dataFilePath)))
      return false;

  const std::string stem = pathString(src.stem());
  const fs::path assetPath =
      PhFilePath::resolve(assetDir) / PhFilePath::fromUtf8(stem + ".asset");

  PhAsset asset;
  asset.id = PhAsset::generateId();
  asset.typeName = typeForExtension(ext.empty() ? ext : ext.substr(1));
  asset.mode = "copy";
  asset.source = makeAssetSourcePath(pathString(dataFilePath));
  asset.originalName =
      pathString(src.stem()); // base name; extension is in source

  if (!asset.save(pathString(assetPath)))
    return false;
  return loadAsset(pathString(assetPath));
}

bool PhAssetServer::importFolderAsCopy(const std::string &sourceDir,
                                       const std::string &assetDir) {
  const fs::path src = PhFilePath::resolve(sourceDir);
  if (!PhFile::exists(sourceDir) || !PhFile::isDirectory(sourceDir))
    return false;

  const fs::path destRoot = PhFilePath::resolve(assetDir) / src.filename();

  std::error_code ec;
  // Bring the whole tree so a model's sibling data (meshes/textures referenced
  // through a relative assetdir) resolves from the copy -- a single-file copy
  // would leave the scene unable to load them.
  fs::copy(src, destRoot,
           fs::copy_options::recursive | fs::copy_options::overwrite_existing,
           ec);
  if (ec)
    return false;

  // Give every importable file in the tree a .asset so the folder browses as
  // ordinary folders of ordinary resources (each texture/mesh its own asset),
  // not as one opaque bundle. Non-resource files stay as plain data.
  for (const auto &entry : fs::recursive_directory_iterator(destRoot, ec)) {
    if (!entry.is_regular_file())
      continue;
    const std::string ext = pathString(entry.path().extension()); // incl. '.'
    if (ext.size() < 2)
      continue;
    if (!isSourceBackedResource(
            PhTypeRegistry::getTypeByName(typeForExtension(ext.substr(1)))))
      continue;

    const fs::path assetPath =
        entry.path().parent_path() /
        PhFilePath::fromUtf8(pathString(entry.path().stem()) + ".asset");
    if (fs::exists(assetPath))
      continue;

    PhAsset asset;
    asset.id = PhAsset::generateId();
    asset.typeName = typeForExtension(ext.substr(1));
    asset.mode = "copy";
    asset.source = makeAssetSourcePath(pathString(entry.path()));
    asset.originalName = pathString(entry.path().stem());
    if (asset.save(pathString(assetPath)))
      loadAsset(pathString(assetPath));
  }
  return true;
}

bool PhAssetServer::createAsset(const std::string &typeName,
                                const std::string &assetPath) {
  const std::string canonicalType = canonicalAssetTypeName(typeName);
  PhAsset asset;
  asset.id = PhAsset::generateId();
  asset.typeName = canonicalType;
  asset.mode = "internal";
  const fs::path resolvedAssetPath = PhFilePath::resolve(assetPath);
  asset.originalName =
      pathString(resolvedAssetPath.stem()); // base name, no ext

  if (isSceneType(canonicalType)) {
    const auto dataPath =
        fs::path(resolvedAssetPath).replace_extension(".scene");
    asset.source = makeAssetSourcePath(pathString(dataPath));
    PhFile file(pathString(dataPath));
    if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
      return false;
    if (!file.write("{}"))
      return false;
  } else {
    // Instance-backed resource: its data is a sibling .res TOML, rewritten
    // from the live resource by saveInstanceAssets() on project save.
    const auto dataPath = fs::path(resolvedAssetPath).replace_extension(".res");
    asset.source = makeAssetSourcePath(pathString(dataPath));
    PhFile file(pathString(dataPath));
    if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
      return false;
    if (!file.write("# PhantomStudio resource instance\n"))
      return false;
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
    PhTypeInfo *ti = PhTypeRegistry::getTypeByName(asset->typeName);
    if (!isSourceBackedResource(ti))
      continue; // scenes / unknown types are not preloaded as resources
    // Heavy or on-demand resources opt out via type_meta("preload", false).
    PhVariant preload = ti->getMetadata("preload");
    if (preload.isValid() && !preload.toBool())
      continue;
    const std::string &id = asset->id;
    if (rs->isCreated(id))
      continue;
    const std::string source = resolveSource(*asset);
    rs->createAsyncInternal(
        id, [ti, source]() { return makeResource(ti, source); });
  }
}

bool PhAssetServer::openAsset(const std::string &assetPath,
                              PhResourceServer *rs) {
  if (!rs)
    return false;
  const PhAsset *asset = getByPath(assetPath);
  if (!asset || !asset->isValid())
    return false;

  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(asset->typeName);
  if (!isSourceBackedResource(ti))
    return true; // not a source-backed resource (e.g. a scene) — nothing to
                 // open

  const std::string source = resolveSource(*asset);
  auto resource = rs->createInternal(
      asset->id, [ti, source]() { return makeResource(ti, source); });

  // Containers expose their subresources as first-class, stably-id'd resources
  // so they resolve/serialize like any other (e.g. imported model meshes).
  if (auto *container = dynamic_cast<PhResourceContainer *>(resource.get()))
    container->publishInto(*rs);
  return true;
}

bool PhAssetServer::openAssetById(const std::string &id, PhResourceServer *rs) {
  auto it = _idToPath.find(id);
  if (it == _idToPath.end())
    return false;
  return openAsset(it->second, rs);
}

std::string PhAssetServer::typeForExtension(const std::string &ext) {
  const auto &map = extensionTypeMap();
  auto it = map.find(ext);
  return it != map.end() ? it->second : "file";
}

std::string PhAssetServer::makeAssetSourcePath(const std::string &path) {
  const fs::path resolvedPath = PhFilePath::resolve(path);
  const fs::path absolutePath = fs::absolute(resolvedPath).lexically_normal();
  const fs::path assetsRoot =
      fs::absolute(PhFilePath::assetsRoot()).lexically_normal();

  fs::path relativePath;
  if (isPathInside(absolutePath, assetsRoot, relativePath)) {
    if (relativePath == ".")
      return std::string(PhFilePath::AssetsPrefix);
    return std::string(PhFilePath::AssetsPrefix) +
           genericPathString(relativePath);
  }

  return pathString(absolutePath);
}

std::vector<std::string> PhAssetServer::availableAssetTypes() const {
  std::vector<std::string> result;
  for (const char *baseName : {"PhResource", "PhScene"}) {
    PhTypeInfo *base = PhTypeRegistry::getTypeByName(baseName);
    if (!base)
      continue;
    for (PhTypeInfo *ti : PhTypeRegistry::getAllDerivedTypes(base)) {
      if (ti->isAbstract() || ti->getConstructorCount() == 0)
        continue;
      // File-backed types (extensions meta) come in through import, not
      // creation, unless a type explicitly supports internal authoring.
      const PhVariant creatable = ti->getMetadata("creatable");
      const bool internalCreatable = creatable.isValid() && creatable.toBool();
      if (ti->getMetadata("extensions").isValid() && !internalCreatable)
        continue;
      result.push_back(ti->getName());
    }
  }
  std::ranges::sort(result);
  result.erase(std::ranges::unique(result).begin(), result.end());
  return result;
}

void PhAssetServer::saveInstanceAssets(PhResourceServer *rs) const {
  if (!rs)
    return;
  for (const auto &[path, asset] : _byPath) {
    if (asset.mode != "internal")
      continue;
    const std::string src = resolveSource(asset);
    if (!src.ends_with(".res"))
      continue;
    auto res = rs->getById(asset.id);
    if (!res)
      continue;
    auto *ti = PhTypeRegistry::getType(&typeid(*res));
    if (!ti)
      continue;
    PhArchiveRefResolver resolver = engineRefResolver();
    PhArchive node = PhReflectionArchive::save(res.get(), ti, &resolver);
    PhFile file(src);
    if (file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
      file.write(node.dump(PhArchive::Format::TOML));
  }
}

bool PhAssetServer::loadInstanceData(void *obj, PhTypeInfo *typeInfo,
                                     const std::string &resPath) {
  if (!obj || !typeInfo)
    return false;
  PhFile file(resPath);
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return true; // freshly created asset — keep defaults

  bool ok = false;
  PhArchive node =
      PhArchive::parse(file.readAll(), PhArchive::Format::TOML, &ok);
  if (ok && node.isObject()) {
    PhArchiveRefResolver resolver = engineRefResolver();
    PhReflectionArchive::load(obj, typeInfo, node, &resolver);
  }
  return true;
}

bool PhAssetServer::deleteAsset(const std::string &assetPath) {
  // Resolve the backing source from the in-memory asset, falling back to the
  // .asset on disk. The registry can be out of sync with what the browser shows
  // (a scan/path mismatch leaves getByPath empty); without the fallback the
  // .asset would be trashed and its data file (e.g. a copied .xml) orphaned.
  std::string source;
  if (const PhAsset *asset = getByPath(assetPath))
    source = asset->source;
  else if (PhFile::exists(assetPath)) {
    const PhAsset onDisk = PhAsset::load(assetPath);
    if (onDisk.isValid())
      source = onDisk.source;
  }
  // A copied source and a reference's own .ref both live in the project and go
  // with the asset; the external file a .ref points to is left untouched (it is
  // read out of the .ref, never named here).
  if (!source.empty()) {
    const std::string src = PhFile::resolvePath(source);
    if (PhFile::exists(src))
      PhFile::moveToTrash(src);
  }
  unloadAsset(assetPath);
  return PhFile::moveToTrash(assetPath);
}

bool PhAssetServer::renameAsset(const std::string &assetPath,
                                const std::string &newBaseName) {
  const fs::path resolved = PhFile::resolvePath(assetPath);
  const fs::path dir = resolved.parent_path();

  if (const PhAsset *asset = getByPath(assetPath);
      asset && !asset->source.empty()) {
    const std::string srcResolved = PhFile::resolvePath(asset->source);
    if (PhFile::exists(srcResolved)) {
      const fs::path srcPath(srcResolved);
      const std::string newName = newBaseName + pathString(srcPath.extension());
      const fs::path newSrc =
          srcPath.parent_path() / PhFilePath::fromUtf8(newName);
      if (PhFile::rename(srcResolved, pathString(newSrc))) {
        PhAsset updated = *asset;
        updated.source = makeAssetSourcePath(pathString(newSrc));
        updated.originalName = newBaseName; // base name; extension is in source
        updated.save(assetPath);
      }
    }
  }

  unloadAsset(assetPath);
  const fs::path newAssetPath =
      dir / PhFilePath::fromUtf8(newBaseName + ".asset");
  if (!PhFile::rename(assetPath, pathString(newAssetPath)))
    return false;
  return loadAsset(pathString(newAssetPath));
}

std::string
PhAssetServer::uniqueAssetBaseName(const std::string &dir,
                                   const std::string &baseName,
                                   const std::string &excludePath) const {
  const fs::path dirPath = PhFilePath::resolve(dir);
  const fs::path exclude =
      excludePath.empty() ? fs::path{} : PhFilePath::resolve(excludePath);
  auto taken = [&](const std::string &name) {
    const fs::path p = dirPath / (name + ".asset");
    if (!fs::exists(p))
      return false;
    std::error_code ec; // p exists; the excluded asset (if any) is our own file
    return exclude.empty() || !fs::equivalent(p, exclude, ec);
  };
  if (!taken(baseName))
    return baseName;
  for (int n = 1;; ++n) {
    const std::string candidate = baseName + " " + std::to_string(n);
    if (!taken(candidate))
      return candidate;
  }
}

bool PhAssetServer::createFolder(const std::string &parentDir,
                                 const std::string &name) {
  const fs::path target =
      PhFilePath::resolve(parentDir) / PhFilePath::fromUtf8(name);
  return PhFile::makeDir(pathString(target));
}

bool PhAssetServer::deleteFolder(const std::string &dirPath) {
  const fs::path root = canonicalPath(dirPath);
  std::vector<std::string> contained;
  for (const auto &[path, asset] : _byPath) {
    fs::path rel;
    if (isPathInside(pathFromString(path), root, rel))
      contained.push_back(path);
  }
  for (const std::string &p : contained)
    unloadAsset(p);
  return PhFile::moveToTrash(dirPath);
}

bool PhAssetServer::renameFolder(const std::string &dirPath,
                                 const std::string &newName) {
  const fs::path resolved = PhFile::resolvePath(dirPath);
  const fs::path root = canonicalPath(dirPath);

  std::vector<std::string> contained;
  for (const auto &[path, asset] : _byPath) {
    fs::path rel;
    if (isPathInside(pathFromString(path), root, rel))
      contained.push_back(path);
  }
  for (const std::string &p : contained)
    unloadAsset(p);

  const fs::path newDir =
      resolved.parent_path() / PhFilePath::fromUtf8(newName);
  if (!PhFile::rename(dirPath, pathString(newDir)))
    return false;
  scanDirectory(pathString(newDir));
  return true;
}

PH_REGISTRATION {
  PhType<PhAssetServer>("PhAssetServer")
      .method("loadAsset", &PhAssetServer::loadAsset)
      .parameter_names({"assetPath"})
      .method("scanDirectory", &PhAssetServer::scanDirectory)
      .parameter_names({"rootPath"})
      .method("unloadAsset", &PhAssetServer::unloadAsset)
      .parameter_names({"assetPath"})
      .method("assetById", &PhAssetServer::assetById)
      .parameter_names({"id"})
      .method("assetByPath", &PhAssetServer::assetByPath)
      .parameter_names({"assetPath"})
      .method("assetPaths", &PhAssetServer::assetPaths)
      .method("assetPathsOfType", &PhAssetServer::assetPathsOfType)
      .parameter_names({"typeName"})
      .method("importAsReference", &PhAssetServer::importAsReference)
      .method("importAsCopy", &PhAssetServer::importAsCopy)
      .method("createAsset", &PhAssetServer::createAsset)
      .method("deleteAsset", &PhAssetServer::deleteAsset)
      .method("renameAsset", &PhAssetServer::renameAsset)
      .method("openAsset", &PhAssetServer::openAsset)
      .parameter_names({"assetPath", "resourceServer"})
      .method("openAssetById", &PhAssetServer::openAssetById)
      .parameter_names({"id", "resourceServer"})
      .method("preloadAll", &PhAssetServer::preloadAll)
      .parameter_names({"resourceServer"})
      .method("saveInstanceAssets", &PhAssetServer::saveInstanceAssets)
      .parameter_names({"resourceServer"})
      .method("availableAssetTypes", &PhAssetServer::availableAssetTypes)
      .method("createFolder", &PhAssetServer::createFolder)
      .method("deleteFolder", &PhAssetServer::deleteFolder)
      .method("renameFolder", &PhAssetServer::renameFolder)
      .type_meta("description", "Asset import and file management operations");
}
