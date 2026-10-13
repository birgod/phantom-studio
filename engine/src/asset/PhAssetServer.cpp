#include "PhAssetServer.hpp"
#include "PhAssetTypeDesc.hpp"
#include "PhFileAssetImporter.hpp"
#include <PhArchive.hpp>
#include <PhArchiveFile.hpp>
#include <PhEngine.hpp>
#include <PhFile.hpp>
#include <PhFilePath.hpp>
#include <PhImageTextureResource.hpp>
#include <PhLog.hpp>
#include <PhObject.hpp>
#include <PhObjectRegistry.hpp>
#include <PhReflection.hpp>
#include <PhReflectionArchive.hpp>
#include <PhResource.hpp>
#include <PhResourceContainer.hpp>
#include <PhResourceServer.hpp>
#include <PhScene.hpp>
#include <PhSceneContainer3dResource.hpp>
#include <PhScriptingServer.hpp>
#include <PhTextureResource.hpp>
#include <PhTypeChain.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>
#include <algorithm>
#include <cctype>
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

// Types whose "New" writes a file of their own format. Declared on the type,
// so a plugin's text-ish resource behaves the same with no changes here.
bool createsSourceFile(const std::string &typeName) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
  return type &&
         PhTypeChain::metadataBool(type, PhMeta::CreatesSourceFile, false);
}

// What a new source file starts with. Only scripting has anything to say here,
// and it is the language backend that says it: an empty .cs declares no class
// and so could never be attached to anything.
std::string sourceFileTemplate(const std::string &extension,
                               const std::string &assetName,
                               const std::string &baseTypeName) {
  auto *scripting = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (!scripting)
    return {};
  const std::string language = scripting->getLanguageForExtension(extension);
  return language.empty()
             ? std::string{}
             : scripting->getSourceTemplate(language, assetName, baseTypeName);
}

bool isSceneType(const std::string &typeName) {
  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeName);
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("Scene");
  return ti && base && PhTypeRegistry::isDerivedFrom(ti, base);
}

std::string canonicalAssetTypeName(const std::string &typeName) {
  if (PhTypeRegistry::getTypeByName(typeName))
    return typeName;
  if (typeName.ends_with("Resource"))
    return typeName;

  const std::string candidate = typeName + "Resource";
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(candidate);
  PhTypeInfo *resourceBase = PhTypeRegistry::getTypeByName("Resource");
  if (type && resourceBase &&
      (type == resourceBase ||
       PhTypeRegistry::isDerivedFrom(type, resourceBase)))
    return candidate;

  return typeName;
}

} // namespace

// Resolver backed by the resource/asset servers: refType ids are reconnected to
// live resources, opening the referenced asset on demand if not yet loaded.
PhArchiveRefResolver PhAssetServer::referenceResolver() {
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
    if (!rs)
      return {};
    // Cached, or opened on demand -- opening hands the resource straight back,
    // so the id is resolved once either way.
    auto obj = rs->getById(id);
    if (!obj)
      if (auto *as = PhEngine::getInstance().getSubsystem<PhAssetServer>()) {
        // A sub-resource is published when the asset that owns it opens.
        const std::string owner = PhSubAsset::ownerOf(id);
        obj = as->openAssetById(owner);
        if (owner != id)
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

PhVariant PhAssetServer::resolveReference(const std::string &id,
                                          PhTypeInfo *holder,
                                          PhTypeInfo *target,
                                          std::string *error) {
  const std::type_info *wrapper =
      holder ? &holder->getTypeInfo() : &typeid(void);
  if (id.empty())
    return PhVariant::fromSharedPtr(std::shared_ptr<void>(), wrapper);

  PhVariant resolved = referenceResolver().resolve(id, holder);
  PhObject *object = nullptr;
  if (resolved.isValid())
    object = static_cast<PhObject *>(resolved.getObjectRef().get());
  else if ((object = PhObjectRegistry::resolve(id)))
    // A live object that is not a resource: not owned by the reference.
    resolved = PhVariant::fromSharedPtr(
        std::shared_ptr<void>(std::shared_ptr<void>{}, object), wrapper);
  if (!object) {
    if (error)
      *error = "nothing has the id " + id;
    return {};
  }

  PhTypeInfo *actual = object->getTypeInfo();
  if (target && actual && actual != target &&
      !PhTypeRegistry::isDerivedFrom(actual, target)) {
    if (error)
      *error =
          id + " is a " + actual->getName() + ", not a " + target->getName();
    return {};
  }
  return resolved;
}

namespace {

// An asset created in the project rather than imported keeps its resource as a
// reflected .res TOML. The format is the asset server's, not the resource's.
bool isInstanceData(const std::string &source) {
  return source.ends_with(".res");
}

// Restore the most derived type's properties, so a subclass (a plugin's
// device, a script resource's language) comes back without asking.
void loadInstanceData(PhResource &resource, const std::string &resPath) {
  const std::optional<PhArchive> node =
      PhArchiveFile::read(resPath, PhArchive::Format::TOML);
  if (!node || !node->isObject())
    return; // freshly created asset -- keep defaults
  PhArchiveRefResolver resolver = PhAssetServer::referenceResolver();
  PhReflectionArchive::load(&resource, resource.getTypeInfo(), *node,
                            &resolver);
}

// Generic source-backed resource factory: instantiate the reflected type and
// hand it its source path. Shared by openAsset / preloadAll — no per-type code.
bool isSourceBackedResource(PhTypeInfo *ti) {
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("Resource");
  return ti && base && PhTypeRegistry::isDerivedFrom(ti, base) &&
         !ti->isAbstract() && ti->getConstructorCount() > 0;
}

std::shared_ptr<PhResource> makeResource(PhTypeInfo *ti,
                                         const std::string &source) {
  PhVariant created = ti->create();
  auto res = std::static_pointer_cast<PhResource>(created.getObjectRef());
  if (res) {
    // Read back here, symmetric with saveInstanceAsset(): a .res written for
    // every type must be restored for every type, not only the ones that ask.
    if (isInstanceData(source))
      loadInstanceData(*res, source);
    else
      res->loadSource(source);
    // Give it the source base name (matches the asset's originalName) so it
    // shows a readable name everywhere instead of falling back to its id.
    if (res->getName().empty())
      res->setName(pathString(pathFromString(source).stem()));
  }
  return res;
}

} // namespace

bool PhAssetServer::initialize() {
  // Catch-alls at the lowest priority; any format-specific importer wins.
  registerImporter(std::make_shared<PhFileAssetImporter>());
  registerImporter(std::make_shared<PhFolderAssetImporter>());
  return true;
}

void PhAssetServer::finalize() {
  _idToPath.clear();
  _byPath.clear();
  _importers.clear();
  _mounts.clear();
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

int PhAssetServer::mountPluginAssets(const std::string &pluginId,
                                     const std::string &root) {
  const std::string canonical = canonicalPath(root);
  if (!fs::is_directory(pathFromString(canonical)))
    return 0;

  unmountPluginAssets(pluginId);
  _mounts.push_back({pluginId,
                     std::string(PhFilePath::PluginPrefix) + pluginId + "/",
                     canonical});
  return scanDirectory(canonical);
}

void PhAssetServer::unmountPluginAssets(const std::string &pluginId) {
  auto it = std::ranges::find(_mounts, pluginId, &PhAssetMount::pluginId);
  if (it == _mounts.end())
    return;

  const fs::path root = pathFromString(it->root);
  std::vector<std::string> owned;
  for (const auto &[path, asset] : _byPath) {
    fs::path relative;
    if (isPathInside(pathFromString(path), root, relative))
      owned.push_back(path);
  }
  for (const auto &path : owned)
    unloadAsset(path);

  _mounts.erase(it);
}

const PhAssetMount *PhAssetServer::mountFor(const std::string &path) const {
  const fs::path resolved = PhFilePath::resolve(path);
  for (const auto &mount : _mounts) {
    fs::path relative;
    if (resolved == pathFromString(mount.root) ||
        isPathInside(resolved, pathFromString(mount.root), relative))
      return &mount;
  }
  return nullptr;
}

bool PhAssetServer::refuseReadOnly(const std::string &path,
                                   const char *action) const {
  const PhAssetMount *mount = mountFor(path);
  if (!mount)
    return false;
  PH_LOG_WARN("PhAssetServer: cannot {} '{}' -- it belongs to the {} plugin "
              "and plugin assets are read-only",
              action, path, mount->pluginId);
  return true;
}

void PhAssetServer::unloadAsset(const std::string &assetPath) {
  std::string canonical = canonicalPath(assetPath);
  auto it = _byPath.find(canonical);
  if (it == _byPath.end())
    return;
  _idToPath.erase(it->second.id);
  _byPath.erase(it);
}

std::string PhAssetServer::pathForId(const std::string &id) const {
  auto it = _idToPath.find(id);
  return it == _idToPath.end() ? std::string{} : it->second;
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

void PhAssetServer::registerImporter(
    std::shared_ptr<PhAssetImporter> importer) {
  if (!importer)
    return;
  unregisterImporter(importer->name());
  _importers.push_back(std::move(importer));
}

void PhAssetServer::unregisterImporter(const std::string &name) {
  std::erase_if(_importers,
                [&name](const auto &i) { return i && i->name() == name; });
}

PhAssetImporter *
PhAssetServer::importerFor(const std::string &sourcePath) const {
  const PhImportProbe probe = PhImportProbe::forPath(sourcePath);
  PhAssetImporter *best = nullptr;
  for (const auto &importer : _importers) {
    if (!importer || !importer->canImport(probe))
      continue;
    // Highest priority wins; a later registration breaks ties, so a plugin can
    // replace a built-in at the same priority.
    if (!best || importer->priority() >= best->priority())
      best = importer.get();
  }
  return best;
}

bool PhAssetServer::canImport(const std::string &sourcePath) const {
  return importerFor(sourcePath) != nullptr;
}

PhImportResult PhAssetServer::importAsset(const std::string &sourcePath,
                                          const std::string &assetDir,
                                          PhAssetMode mode,
                                          const std::string &options) {
  if (refuseReadOnly(assetDir, "import into"))
    return PhImportResult::failure();

  PhAssetImporter *importer = importerFor(sourcePath);
  if (!importer || !PhFile::exists(sourcePath))
    return PhImportResult::failure();

  PhImportContext context;
  context.sourcePath = sourcePath;
  context.targetDir = assetDir;
  context.mode = mode;
  context.options = options;

  PhImportResult result = importer->import(context);
  if (!result.succeeded)
    return PhImportResult::failure();

  // Identity belongs to the imported source, not to the descriptor filename.
  // A folder importer may move mug.png from mug.asset to mug.png.asset when it
  // discovers a same-stem scene. Preserve ids within the destination folder so
  // that repair does not break existing references.
  std::unordered_map<std::string, std::string> idsBySource;
  for (const auto &[path, asset] : _byPath) {
    const fs::path parent = pathFromString(path).parent_path();
    const std::string key =
        pathString(parent) + '\n' + canonicalPath(resolveSource(asset));
    idsBySource.emplace(key, asset.id);
  }
  for (auto &imported : result.assets) {
    const fs::path parent =
        pathFromString(canonicalPath(imported.assetPath)).parent_path();
    const std::string key = pathString(parent) + '\n' +
                            canonicalPath(resolveSource(imported.asset));
    if (const auto existing = idsBySource.find(key);
        existing != idsBySource.end())
      imported.asset.id = existing->second;
  }

  // Record what produced each asset so reimport can find the importer again,
  // then write and register them.
  for (auto &imported : result.assets) {
    imported.asset.importer = importer->name();
    imported.asset.importOptions = options;
    if (imported.asset.save(imported.assetPath))
      loadAsset(imported.assetPath);
  }
  return result;
}

bool PhAssetServer::reimport(const std::string &assetPath) {
  if (refuseReadOnly(assetPath, "reimport"))
    return false;
  const PhAsset *existing = getByPath(assetPath);
  if (!existing)
    return false;
  const PhAsset previous = *existing;
  if (previous.importer.empty())
    return false; // internally authored: nothing to re-run

  PhAssetImporter *importer = nullptr;
  for (const auto &candidate : _importers)
    if (candidate && candidate->name() == previous.importer)
      importer = candidate.get();
  if (!importer)
    return false;

  // Re-run against the file the asset already points at, in place.
  PhImportContext context;
  context.sourcePath = resolveSource(previous);
  context.targetDir =
      pathString(pathFromString(canonicalPath(assetPath)).parent_path());
  context.mode = previous.mode;
  context.options = previous.importOptions;
  if (!PhFile::exists(context.sourcePath))
    return false;

  PhImportResult result = importer->import(context);
  if (!result.succeeded || result.assets.empty())
    return false;

  // Keep the original id so every existing reference stays valid.
  for (auto &imported : result.assets) {
    if (imported.assetPath == previous.source ||
        canonicalPath(imported.assetPath) == canonicalPath(assetPath))
      imported.asset.id = previous.id;
    imported.asset.importer = importer->name();
    imported.asset.importOptions = previous.importOptions;
    if (imported.asset.save(imported.assetPath))
      loadAsset(imported.assetPath);
  }
  return true;
}

bool PhAssetServer::createAsset(const std::string &typeName,
                                const std::string &assetPath,
                                const std::string &sourceExtension,
                                const std::string &baseTypeName) {
  if (refuseReadOnly(assetPath, "create an asset in"))
    return false;
  const std::string canonicalType = canonicalAssetTypeName(typeName);
  PhAsset asset;
  asset.id = PhAsset::generateId();
  asset.typeName = canonicalType;
  asset.mode = PhAssetMode::Internal;
  const fs::path resolvedAssetPath = PhFilePath::resolve(assetPath);
  asset.originalName =
      pathString(resolvedAssetPath.stem()); // base name, no ext

  if (isSceneType(canonicalType)) {
    const auto dataPath =
        fs::path(resolvedAssetPath).replace_extension(".scene");
    asset.source = makeAssetSourcePath(pathString(dataPath));
    // An empty scene, written by its own type: each kind of scene keeps its
    // own format in a .scene.
    PhTypeInfo *sceneType = PhTypeRegistry::getTypeByName(canonicalType);
    auto scene = sceneType ? std::static_pointer_cast<PhScene>(
                                 sceneType->create().getObjectRef())
                           : nullptr;
    if (!scene || !scene->saveToFile(pathString(dataPath)))
      return false;
  } else if (createsSourceFile(canonicalType)) {
    // A format the user edits directly: the asset gets a real file of that
    // kind. Anything else could not be opened in another editor, watched for
    // changes, or imported by name.
    const auto &extensions = PhAssetTypes::describe(canonicalType).extensions;
    // No format claimed (a script with no language plugin loaded): a file of
    // some other kind would be an asset nothing can open.
    if (extensions.empty()) {
      PH_LOG_WARN("PhAssetServer: nothing reads a new {} right now -- the "
                  "plugin for its format may be turned off",
                  canonicalType);
      return false;
    }
    std::string extension = extensions.front();
    // Only a format the type actually claims: a caller asking for one it does
    // not would otherwise produce an asset nothing can open.
    if (!sourceExtension.empty()) {
      const std::string requested = sourceExtension.front() == '.'
                                        ? sourceExtension.substr(1)
                                        : sourceExtension;
      if (std::find(extensions.begin(), extensions.end(), requested) !=
          extensions.end())
        extension = requested;
    }
    const auto dataPath =
        fs::path(resolvedAssetPath).replace_extension("." + extension);
    // Copy, not Internal: the file belongs to the project and dies with the
    // asset, exactly like an imported one.
    asset.mode = PhAssetMode::Copy;
    asset.source = makeAssetSourcePath(pathString(dataPath));
    PhFile file(pathString(dataPath));
    if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
      return false;
    if (!file.write(
            sourceFileTemplate(extension, asset.originalName, baseTypeName)))
      return false;
  } else {
    // Instance-backed resource: its data is a sibling .res TOML, rewritten
    // from the live resource by saveInstanceAssets() on project save.
    const auto dataPath = fs::path(resolvedAssetPath).replace_extension(".res");
    asset.source = makeAssetSourcePath(pathString(dataPath));
    if (!PhArchiveFile::write(pathString(dataPath), PhArchive::object(),
                              PhArchive::Format::TOML))
      return false;
  }

  if (!asset.save(assetPath))
    return false;
  return loadAsset(assetPath);
}

std::string PhAssetServer::resolveSource(const PhAsset &asset) {
  // Every mode names its data file directly: copies and internal assets through
  // an assets:// URI, references through an absolute external path.
  return PhFile::resolvePath(asset.source);
}

void PhAssetServer::preloadAll() {
  PhResourceServer *rs = resourceServer();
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

void PhAssetServer::setResourceServer(PhResourceServer *rs) {
  _resourceServer = rs;
}

PhResourceServer *PhAssetServer::resourceServer() const {
  return _resourceServer
             ? _resourceServer
             : PhEngine::getInstance().getSubsystem<PhResourceServer>();
}

std::shared_ptr<PhResource>
PhAssetServer::openAsset(const std::string &assetPath) {
  PhResourceServer *rs = resourceServer();
  const PhAsset *asset = getByPath(assetPath);
  if (!rs || !asset || !asset->isValid())
    return nullptr;

  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(asset->typeName);
  if (!isSourceBackedResource(ti))
    return nullptr; // not source-backed (e.g. a scene) -- nothing to open

  const std::string source = resolveSource(*asset);
  auto resource = rs->createInternal(
      asset->id, [ti, source]() { return makeResource(ti, source); });

  // Containers expose their subresources as first-class, stably-id'd resources
  // so they resolve/serialize like any other (e.g. imported model meshes).
  if (auto *container = dynamic_cast<PhResourceContainer *>(resource.get()))
    container->publishInto(*rs);
  return resource;
}

std::shared_ptr<PhResource>
PhAssetServer::openAssetById(const std::string &id) {
  auto it = _idToPath.find(id);
  if (it == _idToPath.end())
    return nullptr;
  return openAsset(it->second);
}

std::string PhAssetServer::typeForExtension(const std::string &ext) {
  return PhAssetTypes::typeForExtension(ext);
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
  for (const char *baseName : {"Resource", "Scene"}) {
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

bool PhAssetServer::saveInstanceAsset(const std::string &assetPath) const {
  PhResourceServer *rs = resourceServer();
  if (!rs)
    return false;
  // By the path the asset is known by, as every other lookup is: the one it
  // is asked for by may reach the same file another way -- through a symbolic
  // link, as everything under macOS's temporary directory does.
  const PhAsset *known = getByPath(assetPath);
  if (!known)
    return false;
  const PhAsset &asset = *known;
  if (asset.mode != PhAssetMode::Internal)
    return false;
  // A plugin's own instance assets are part of its bundle, not of the project
  // being saved.
  if (mountFor(assetPath))
    return false;
  const std::string src = resolveSource(asset);
  if (!isInstanceData(src))
    return false;
  auto res = rs->getById(asset.id);
  if (!res)
    return false;
  auto *ti = res->getTypeInfo();
  if (!ti)
    return false;

  PhArchiveRefResolver resolver = PhAssetServer::referenceResolver();
  return PhArchiveFile::write(
      src, PhReflectionArchive::save(res.get(), ti, &resolver),
      PhArchive::Format::TOML);
}

void PhAssetServer::saveInstanceAssets() const {
  for (const auto &[path, asset] : _byPath)
    saveInstanceAsset(path);
}

bool PhAssetServer::deleteAsset(const std::string &assetPath) {
  if (refuseReadOnly(assetPath, "delete"))
    return false;
  // Resolve the backing source from the in-memory asset, falling back to the
  // .asset on disk. The registry can be out of sync with what the browser shows
  // (a scan/path mismatch leaves getByPath empty); without the fallback the
  // .asset would be trashed and its data file (e.g. a copied .xml) orphaned.
  std::string source;
  std::string id;
  if (const PhAsset *asset = getByPath(assetPath)) {
    id = asset->id;
    if (asset->ownsSource())
      source = asset->source;
  } else if (PhFile::exists(assetPath)) {
    const PhAsset onDisk = PhAsset::load(assetPath);
    if (onDisk.isValid()) {
      id = onDisk.id;
      if (onDisk.ownsSource())
        source = onDisk.source;
    }
  }
  // Only a project-owned data file goes with the asset; an external file a
  // reference asset points at is never touched.
  if (!source.empty()) {
    const std::string src = PhFile::resolvePath(source);
    if (PhFile::exists(src))
      PhFile::moveToTrash(src);
  }
  // A script asset also defined types. Told after the file is gone, so a
  // language that recompiles the project does it without the deleted script.
  // Asked of every asset rather than only the ones that look like scripts: the
  // scripting server answers by whether it loaded a module from this id, which
  // is the fact that matters and the only one it can be wrong about.
  if (!id.empty())
    if (auto *scripting =
            PhEngine::getInstance().getSubsystem<PhScriptingServer>())
      scripting->forgetScriptAsset(id);
  unloadAsset(assetPath);
  return PhFile::moveToTrash(assetPath);
}

bool PhAssetServer::renameAsset(const std::string &assetPath,
                                const std::string &newBaseName) {
  if (refuseReadOnly(assetPath, "rename"))
    return false;
  // Only something the server knows as an asset has a file to move. A
  // container subresource ("<asset>#mesh:meshes/0") names a mesh published
  // from inside a file and answers to no path at all -- and since a rename
  // creates its target's parent first, walking the string anyway left an empty
  // "<asset>#mesh:meshes" directory behind for the asset browser to show.
  const PhAsset *asset = getByPath(assetPath);
  if (!asset)
    return false;
  const fs::path resolved = pathFromString(PhFile::resolvePath(assetPath));
  const fs::path dir = resolved.parent_path();

  if (!asset->source.empty()) {
    PhAsset updated = *asset;
    updated.originalName = newBaseName; // base name; extension is in source

    // Only a project-owned data file follows the rename; a reference asset just
    // takes the new display name and keeps pointing at the external file.
    const std::string srcResolved = PhFile::resolvePath(asset->source);
    if (asset->ownsSource() && PhFile::exists(srcResolved)) {
      const fs::path srcPath = pathFromString(srcResolved);
      const std::string newName = newBaseName + pathString(srcPath.extension());
      const fs::path newSrc =
          srcPath.parent_path() / PhFilePath::fromUtf8(newName);
      if (PhFile::rename(srcResolved, pathString(newSrc))) {
        updated.source = makeAssetSourcePath(pathString(newSrc));

        // An already-open resource keeps its identity across a rename, so the
        // reload below hands back the cached object rather than building a new
        // one -- it has to be told where its file went. Without this it still
        // points at the old name, and the next save writes the file back under
        // it, which looks exactly like the rename never happened.
        // Instance data was never handed to the resource, so there is nothing
        // for it to follow.
        if (PhResourceServer *rs = resourceServer();
            rs && !isInstanceData(pathString(newSrc)))
          if (auto resource =
                  std::dynamic_pointer_cast<PhResource>(rs->getById(asset->id)))
            resource->sourceMoved(pathString(newSrc));
      }
    }
    updated.save(assetPath);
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
    const fs::path p = dirPath / PhFilePath::fromUtf8(name + ".asset");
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
  if (refuseReadOnly(parentDir, "create a folder in"))
    return false;
  const fs::path target =
      PhFilePath::resolve(parentDir) / PhFilePath::fromUtf8(name);
  return PhFile::makeDir(pathString(target));
}

bool PhAssetServer::deleteFolder(const std::string &dirPath) {
  if (refuseReadOnly(dirPath, "delete the folder"))
    return false;
  const fs::path root = canonicalPath(dirPath);
  std::vector<std::string> contained;
  std::vector<std::string> containedIds;
  for (const auto &[path, asset] : _byPath) {
    fs::path rel;
    if (isPathInside(pathFromString(path), root, rel)) {
      contained.push_back(path);
      containedIds.push_back(asset.id);
    }
  }
  // A folder of scripts is deleted the same way one script is, so the classes
  // in it go the same way too (see deleteAsset).
  if (auto *scripting =
          PhEngine::getInstance().getSubsystem<PhScriptingServer>())
    for (const std::string &id : containedIds)
      scripting->forgetScriptAsset(id);
  for (const std::string &p : contained)
    unloadAsset(p);
  return PhFile::moveToTrash(dirPath);
}

bool PhAssetServer::renameFolder(const std::string &dirPath,
                                 const std::string &newName) {
  if (refuseReadOnly(dirPath, "rename the folder"))
    return false;
  const fs::path resolved = pathFromString(PhFile::resolvePath(dirPath));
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
  PhType<PhAssetServer>("AssetServer")
      .module("Asset")
      .base_class<PhSubsystem>()
      .method("allAssets", &PhAssetServer::allAssets)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The project's assets. An asset id addresses the asset itself as "
            "an object (opened on demand); a model's contents are its "
            "'resources' property, whose ids a mesh or material property "
            "takes.")
      .method("loadAsset", &PhAssetServer::loadAsset)
      .params({"assetPath"})
      .method("scanDirectory", &PhAssetServer::scanDirectory)
      .params({"rootPath"})
      .method("unloadAsset", &PhAssetServer::unloadAsset)
      .params({"assetPath"})
      .method("assetById", &PhAssetServer::assetById)
      .meta(PhMeta::ReadOnly, true)
      .params({"id"})
      .method("assetByPath", &PhAssetServer::assetByPath)
      .meta(PhMeta::ReadOnly, true)
      .params({"assetPath"})
      .method("assetPaths", &PhAssetServer::assetPaths)
      .meta(PhMeta::ReadOnly, true)
      .method("assetPathsOfType", &PhAssetServer::assetPathsOfType)
      .meta(PhMeta::ReadOnly, true)
      .params({"typeName"})
      .method("canImport", &PhAssetServer::canImport)
      .meta(PhMeta::ReadOnly, true)
      .params({"sourcePath"})
      .method("reimport", &PhAssetServer::reimport)
      .params({"assetPath"})
      .method("importAsset", &PhAssetServer::importAsset)
      .params({"sourcePath", "assetDir", "mode", "options"})
      .meta(PhMeta::Description,
            "Turn a file or folder into assets in assetDir (a folder under the "
            "project's assets). mode: Copy (into the project, next to the "
            ".asset) or Reference (the file stays where it is). options: the "
            "importer's settings as TOML, usually empty. Returns what was "
            "made; check succeeded.")
      .method("createAsset", &PhAssetServer::createAsset)
      .params({"typeName", "assetPath", "sourceExtension", "baseTypeName"})
      .method("deleteAsset", &PhAssetServer::deleteAsset)
      .params({"assetPath"})
      .method("renameAsset", &PhAssetServer::renameAsset)
      .params({"assetPath", "newBaseName"})
      .method("openAsset", &PhAssetServer::openAsset)
      .params({"assetPath", "resourceServer"})
      .method("openAssetById", &PhAssetServer::openAssetById)
      .params({"id", "resourceServer"})
      .method("preloadAll", &PhAssetServer::preloadAll)
      .params({"resourceServer"})
      .method("saveInstanceAssets", &PhAssetServer::saveInstanceAssets)
      .params({"resourceServer"})
      .method("availableAssetTypes", &PhAssetServer::availableAssetTypes)
      .meta(PhMeta::ReadOnly, true)
      .method("createFolder", &PhAssetServer::createFolder)
      .params({"parentDir", "name"})
      .method("deleteFolder", &PhAssetServer::deleteFolder)
      .params({"dirPath"})
      .method("renameFolder", &PhAssetServer::renameFolder)
      .params({"dirPath", "newName"})
      .type_meta(PhMeta::Description,
                 "Asset import and file management operations");
}
