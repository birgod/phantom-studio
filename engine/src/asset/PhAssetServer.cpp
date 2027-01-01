#include "asset/PhAssetServer.hpp"

#include "asset/PhAssetTypeDesc.hpp"
#include "asset/PhFileAssetImporter.hpp"
#include "asset/PhSequenceAssetImporter.hpp"
#include "core/PhHostClock.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetMeta.hpp>
#include <command/PhCommandServer.hpp>
#include <core/PhLog.hpp>
#include <core/PhObject.hpp>
#include <core/PhObjectRegistry.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginServer.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/PhResource.hpp>
#include <resource/PhResourceContainer.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/script/PhScriptResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhTextureResource.hpp>
#include <scene/PhScene.hpp>
#include <scripting/PhScriptNaming.hpp>
#include <scripting/PhScriptType.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhArchiveFile.hpp>
#include <serialization/PhIdRemap.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <optional>
#include <ranges>
#include <sstream>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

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

// Weakly: a descriptor about to be written has no file yet, and its folder has
// to read as the registered ones do (/var is /private/var on macOS, and a
// short 8.3 name is a long one on Windows).
std::string canonicalPath(const std::string &path) {
  const fs::path resolved = PhFilePath::resolve(path);
  std::error_code ec;
  const fs::path canonical = fs::weakly_canonical(resolved, ec);
  return pathString(ec ? resolved : canonical);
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

// How long an asset still loading is waited for before its files are touched.
constexpr std::chrono::seconds kLoadWait{30};

std::vector<std::shared_ptr<PhResource>>
openResources(const PhResourceServer *server,
              const std::vector<std::string> &ids) {
  std::vector<std::shared_ptr<PhResource>> open;
  for (const std::string &id : ids)
    if (auto resource = server ? server->findById(id) : nullptr)
      open.push_back(std::move(resource));
  return open;
}

// While the files of what is open go elsewhere, none of it is loading: Windows
// neither moves nor deletes a file while something reads it, and a load that
// began before the resource was told where its file went would find nothing. So
// what loads is waited for, and what is still to load waits until this is gone.
class LoadsPaused {
public:
  explicit LoadsPaused(std::vector<std::shared_ptr<PhResource>> open)
      : _open(std::move(open)) {
    const auto deadline = std::chrono::steady_clock::now() + kLoadWait;
    for (const auto &resource : _open)
      resource->pauseLoads(
          std::max(std::chrono::milliseconds(0),
                   std::chrono::duration_cast<std::chrono::milliseconds>(
                       deadline - std::chrono::steady_clock::now())));
  }
  ~LoadsPaused() {
    for (const auto &resource : _open)
      resource->resumeLoads();
  }
  LoadsPaused(const LoadsPaused &) = delete;
  LoadsPaused &operator=(const LoadsPaused &) = delete;

private:
  const std::vector<std::shared_ptr<PhResource>> _open;
};

// Why a file stayed where it was, as far as it can be told.
void warnNotMoved(const std::string &from, const std::string &to) {
  if (std::error_code ec; fs::exists(pathFromString(to), ec))
    PH_LOG_WARN("PhAssetServer: cannot move '{}' -- '{}' is in the way", from,
                to);
  else
    PH_LOG_WARN("PhAssetServer: cannot move '{}' to '{}' -- it may be in use",
                from, to);
}

// Types whose "New" writes a file of their own format. Declared on the type,
// so a plugin's text-ish resource behaves the same with no changes here.
bool createsSourceFile(const std::string &typeName) {
  PhTypeInfo *type = PhTypeRegistry::findType(typeName);
  return type && type->inheritedMeta(PhMeta::CreatesSourceFile);
}

// What a new source file starts with: what its type says (PhMeta::NewFile),
// else a script's language backend: an empty .cs declares no class and so
// could never be attached to anything.
std::string sourceFileTemplate(const std::string &typeName,
                               const std::string &extension,
                               const std::string &assetName,
                               const std::string &baseTypeName,
                               const std::string &folder) {
  // The type's own (PhMeta::NewFile): a graph that is ready to start.
  if (PhTypeInfo *type = PhTypeRegistry::findType(typeName);
      type && !type->meta(PhMeta::NewFile).empty())
    if (PhMethodInfo *method = type->findMethod(type->meta(PhMeta::NewFile));
        method && method->isStatic()) {
      const PhVariant argument(baseTypeName);
      const PhInvokeResult made = method->tryCall(nullptr, {&argument, 1});
      return made.success ? made.value.toString() : std::string{};
    }
  auto *scripting = PhEngine::instance().findSubsystem<PhScriptingServer>();
  if (!scripting)
    return {};
  const std::string language = scripting->getLanguageForExtension(extension);
  return language.empty() ? std::string{}
                          : scripting->getSourceTemplate(language, assetName,
                                                         baseTypeName, folder);
}

bool isSceneType(const std::string &typeName) {
  PhTypeInfo *ti = PhTypeRegistry::findType(typeName);
  PhTypeInfo *base = PhTypeRegistry::findType("Scene");
  return ti && ti->isDerivedFrom(base);
}

std::string canonicalAssetTypeName(const std::string &typeName) {
  if (PhTypeRegistry::findType(typeName))
    return typeName;
  if (typeName.ends_with("Resource"))
    return typeName;

  const std::string candidate = typeName + "Resource";
  PhTypeInfo *type = PhTypeRegistry::findType(candidate);
  PhTypeInfo *resourceBase = PhTypeRegistry::findType("Resource");
  if (type && type->isDerivedFrom(resourceBase))
    return candidate;

  return typeName;
}

} // namespace

// Resolver backed by the resource/asset servers: refType ids are reconnected to
// live resources, opening the referenced asset on demand if not yet loaded.
PhArchiveRefResolver PhAssetServer::referenceResolver() {
  PhArchiveRefResolver r;
  r.idOf = [](const PhVariant &v) -> std::string {
    if (auto sp = v.objectRef())
      return std::static_pointer_cast<PhObject>(sp)->id();
    return {};
  };
  r.resolve = [](const std::string &id, PhTypeInfo *type) -> PhVariant {
    if (id.empty())
      return {};
    auto *rs = PhEngine::instance().findSubsystem<PhResourceServer>();
    if (!rs)
      return {};
    // Cached, or opened on demand -- opening hands the resource straight back,
    // so the id is resolved once either way.
    auto obj = rs->findById(id);
    if (!obj)
      if (auto *as = PhEngine::instance().findSubsystem<PhAssetServer>()) {
        // A sub-resource is published when the asset that owns it opens.
        const std::string owner = PhSubAsset::ownerOf(id);
        obj = as->openAssetById(owner);
        if (owner != id)
          obj = rs->findById(id);
      }
    if (!obj)
      return {};
    return PhVariant::fromSharedPtr(std::static_pointer_cast<void>(obj),
                                    type ? &type->nativeTypeInfo()
                                         : &typeid(void));
  };
  return r;
}

PhVariant PhAssetServer::resolveReference(const std::string &id,
                                          PhTypeInfo *type,
                                          std::string *error) {
  const std::type_info *wrapper =
      type ? &type->nativeTypeInfo() : &typeid(void);
  if (id.empty())
    return PhVariant::fromSharedPtr(std::shared_ptr<void>(), wrapper);

  PhVariant resolved = referenceResolver().resolve(id, type);
  PhObject *object = nullptr;
  if (resolved.isValid())
    object = static_cast<PhObject *>(resolved.objectRef().get());
  else if ((object = PhObjectRegistry::find(id).get()))
    // A live object that is not a resource: not owned by the reference.
    resolved = PhVariant::fromSharedPtr(
        std::shared_ptr<void>(std::shared_ptr<void>{}, object), wrapper);
  if (!object) {
    if (error)
      *error = "nothing has the id " + id;
    return {};
  }

  PhTypeInfo *actual = object->typeInfo();
  if (type && actual && !actual->isDerivedFrom(type)) {
    if (PhObject *standIn = object->standInFor(*type))
      return PhVariant::fromSharedPtr(
          std::shared_ptr<void>(std::shared_ptr<void>{}, standIn), wrapper);
    if (error)
      *error = id + " is a " + actual->name() + ", not a " + type->name();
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
  PhReflectionArchive::load(&resource, resource.typeInfo(), *node, &resolver);
}

// Generic source-backed resource factory: instantiate the reflected type and
// hand it its source path. Shared by openAsset / preloadAll — no per-type code.
bool isSourceBackedResource(PhTypeInfo *ti) {
  PhTypeInfo *base = PhTypeRegistry::findType("Resource");
  return ti && ti->isDerivedFrom(base) && !ti->isAbstract() &&
         ti->constructorCount() > 0;
}

std::shared_ptr<PhResource> makeResource(PhTypeInfo *ti,
                                         const std::string &source) {
  PhVariant created = ti->create();
  auto res = std::static_pointer_cast<PhResource>(created.objectRef());
  if (res) {
    // Read back here, symmetric with saveInstanceAsset(): a .res written for
    // every type must be restored for every type, not only the ones that ask.
    if (isInstanceData(source))
      loadInstanceData(*res, source);
    else
      res->loadSource(source);
    // Give it the source base name (matches the asset's originalName) so it
    // shows a readable name everywhere instead of falling back to its id.
    if (res->name().empty())
      res->setName(pathString(pathFromString(source).stem()));
  }
  return res;
}

bool pathExists(const fs::path &path) {
  std::error_code ec;
  return fs::exists(path, ec);
}

// Whether something other than `from` itself is at `to`. It is `from` when
// only the case of its name changes, where the file system ignores case.
bool isTakenByAnother(const fs::path &to, const fs::path &from) {
  std::error_code ec;
  return pathExists(to) && !fs::equivalent(to, from, ec);
}

// The first of `baseName`, "<baseName> 1", "<baseName> 2"... that is taken by
// no file with any of these extensions. The files of `own`, one for each
// extension or empty, do not count.
std::string freeBaseName(const fs::path &dir, const std::string &baseName,
                         const std::vector<std::string> &extensions,
                         const std::vector<fs::path> &own = {}) {
  const auto taken = [&](const std::string &name) {
    for (size_t i = 0; i < extensions.size(); ++i)
      if (isTakenByAnother(dir / PhFilePath::fromUtf8(name + extensions[i]),
                           i < own.size() ? own[i] : fs::path{}))
        return true;
    return false;
  };
  std::string name = baseName;
  for (int n = 1; taken(name); ++n)
    name = baseName + " " + std::to_string(n);
  return name;
}

// The extension, dot and all, of the data file a new asset of this type gets.
// Empty when nothing reads its format right now.
std::string newDataExtension(const std::string &canonicalType,
                             const std::string &sourceExtension) {
  if (isSceneType(canonicalType))
    return ".scene";
  // Its data is a sibling .res TOML.
  if (!createsSourceFile(canonicalType))
    return ".res";
  const auto &extensions = PhAssetTypes::describe(canonicalType).extensions;
  if (extensions.empty())
    return {};
  // Only a format the type actually claims: a caller asking for one it does
  // not would otherwise produce an asset nothing can open.
  const std::string requested = sourceExtension.starts_with('.')
                                    ? sourceExtension.substr(1)
                                    : sourceExtension;
  return "." + (std::ranges::find(extensions, requested) != extensions.end()
                    ? requested
                    : extensions.front());
}

// `dir/<stem><extension>`, or the first free of "<stem> 1<extension>",
// "<stem> 2<extension>"...: how a paste names what would otherwise land on
// something already there.
fs::path freePath(const fs::path &dir, const std::string &stem,
                  const std::string &extension) {
  for (int n = 0;; ++n) {
    const std::string name = n == 0 ? stem : stem + " " + std::to_string(n);
    const fs::path candidate = dir / PhFilePath::fromUtf8(name + extension);
    if (!pathExists(candidate))
      return candidate;
  }
}

// The format each scene kind writes its file in (see their archives).
PhArchive::Format sceneFileFormat(const std::string &path) {
  if (path.ends_with(".scene") || path.ends_with(".prefab"))
    return PhArchive::Format::YAML;
  return PhArchive::inferFormat(path);
}

// What can be edited on a resource, as an archive: every persisted property
// but its identity. The id is the asset's and the name the file's, so neither
// is something the user changed.
PhArchive editableState(PhResource &resource) {
  const PhArchiveRefResolver resolver = PhAssetServer::referenceResolver();
  PhArchive state =
      PhReflectionArchive::save(&resource, resource.typeInfo(), &resolver);
  state.remove("__type");
  state.remove("id");
  state.remove("name");
  return state;
}

// The members of `now` that `base` lacks or holds differently. Null rather
// than an empty object when there are none, which is how a file without them
// reads back.
PhArchive changedMembers(const PhArchive &base, const PhArchive &now) {
  PhArchive changed;
  for (const auto &[key, value] : now.members()) {
    const PhArchive *before = base.find(key);
    if (!before || !(*before == value))
      changed[key] = value;
  }
  return changed;
}

// The same values, in whatever order the members are: TOML puts a table after
// the plain values, so what was read from a file is not in the order it was
// written from.
bool holdsTheSame(const PhArchive &a, const PhArchive &b) {
  if (a.isObject() && b.isObject())
    return a.size() == b.size() &&
           std::ranges::all_of(a.members(), [&](const auto &member) {
             const PhArchive *other = b.find(member.first);
             return other && holdsTheSame(member.second, *other);
           });
  if (a.isArray() && b.isArray())
    return std::ranges::equal(a.elements(), b.elements(), holdsTheSame);
  return a == b;
}

// `state` with `changed`'s members in place of its own.
std::shared_ptr<const PhArchive> withMembers(const PhArchive &state,
                                             const PhArchive &changed) {
  auto patched = std::make_shared<PhArchive>(state);
  for (const auto &[key, value] : changed.members())
    (*patched)[key] = value;
  return patched;
}

// Whether what is edited of an asset is its file as a whole: reading that again
// would lose what was not saved yet.
bool isDocument(const std::string &typeName) {
  return isSceneType(typeName) ||
         PhTypeRegistry::isDerivedFrom(typeName, "TextResource") ||
         PhTypeRegistry::isDerivedFrom(typeName, "GraphModelResource");
}

void applyArchive(PhResource &resource, const PhArchive &overrides) {
  if (!overrides.isObject() || overrides.size() == 0)
    return;
  const PhArchiveRefResolver resolver = PhAssetServer::referenceResolver();
  PhReflectionArchive::load(&resource, resource.typeInfo(), overrides,
                            &resolver);
}

} // namespace

bool PhAssetServer::initialize() {
  // Catch-alls at the lowest priority; any format-specific importer wins.
  registerImporter(std::make_shared<PhFileAssetImporter>());
  registerImporter(std::make_shared<PhFolderAssetImporter>());
  registerImporter(std::make_shared<PhSequenceAssetImporter>());
  if (auto *plugins = PhEngine::instance().findSubsystem<PhPluginServer>();
      plugins && _pluginsCallback == 0)
    _pluginsCallback =
        plugins->changed().connect([this](const PhPluginsChangedEvent &event) {
          if (!event.started.empty())
            reviveAbsentValues();
        });
  return true;
}

void PhAssetServer::finalize() {
  if (_pluginsCallback != 0) {
    if (auto *plugins = PhEngine::instance().findSubsystem<PhPluginServer>())
      plugins->changed().disconnect(_pluginsCallback);
    _pluginsCallback = 0;
  }
  if (_historyCallback != 0) {
    if (auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>())
      commands->historyChanged().disconnect(_historyCallback);
    _historyCallback = 0;
  }
  {
    std::lock_guard lock(_modifiedMutex);
    _modifiedAssets.clear();
  }
  _idToPath.clear();
  _byPath.clear();
  _importers.clear();
  _mounts.clear();
  _sweepMemo.clear();
  std::lock_guard lock(_baselineMutex);
  _baselines.clear();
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
  int count = 0;
  for (const std::string &file : PhFile::list(rootPath))
    if (file.ends_with(".asset") && loadAsset(file))
      ++count;
  return count;
}

int PhAssetServer::adoptFolder(const std::string &path) {
  const int count = scanDirectory(path);
  notifyChanged({path});
  return count;
}

void PhAssetServer::unloadProjectAssets() {
  std::vector<std::pair<std::string, std::string>> owned; // path, id
  for (const auto &[path, asset] : _byPath)
    if (!mountFor(path))
      owned.emplace_back(path, asset.id);
  std::unordered_set<std::string> ids;
  for (const auto &[path, id] : owned) {
    unloadAsset(path);
    ids.insert(id);
    std::lock_guard lock(_baselineMutex);
    _baselines.erase(id);
  }
  // Their resources go too, and what a model published of itself: a reference
  // resolves from the cache before it asks for the asset, so one kept would be
  // handed out again as it was left -- its discarded edits in it, nothing to
  // tell it from its file (no baseline), and to the next project made from
  // the same template, which has the same ids.
  if (PhResourceServer *rs = resourceServer())
    for (const std::string &id : rs->createdIds())
      if (ids.contains(PhSubAsset::ownerOf(id)))
        rs->destroy(id);
  // Whoever shows what needs saving hears that these no longer do.
  _modifiedCheckOwed = true;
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

void PhAssetServer::setPluginAssetsOffered(const std::string &pluginId,
                                           bool offered) {
  if (auto it = std::ranges::find(_mounts, pluginId, &PhAssetMount::pluginId);
      it != _mounts.end())
    it->offered = offered;
}

bool PhAssetServer::isOffered(const std::string &assetPath) const {
  const PhAssetMount *mount = mountFor(assetPath);
  return !mount || mount->offered;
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

const PhAsset *PhAssetServer::findById(const std::string &id) const {
  auto it = _idToPath.find(id);
  if (it == _idToPath.end())
    return nullptr;
  auto jt = _byPath.find(it->second);
  return jt != _byPath.end() ? &jt->second : nullptr;
}

const PhAsset *PhAssetServer::findByPath(const std::string &assetPath) const {
  std::string canonical = canonicalPath(assetPath);
  auto it = _byPath.find(canonical);
  return it != _byPath.end() ? &it->second : nullptr;
}

PhAsset PhAssetServer::assetById(const std::string &id) const {
  if (const PhAsset *asset = findById(id))
    return *asset;
  return {};
}

PhAsset PhAssetServer::assetByPath(const std::string &assetPath) const {
  if (const PhAsset *asset = findByPath(assetPath))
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
  PhTypeInfo *base = PhTypeRegistry::findType(canonicalType);
  std::vector<std::string> result;
  for (const auto &[path, asset] : _byPath) {
    if (asset.typeName == canonicalType) {
      result.push_back(path);
    } else if (base) {
      PhTypeInfo *ti = PhTypeRegistry::findType(asset.typeName);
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
  return runImport({sourcePath, assetDir, mode, options, false});
}

PhImportResult PhAssetServer::importBeside(const std::string &sourcePath,
                                           const std::string &assetDir,
                                           PhAssetMode mode,
                                           const std::string &options) {
  return runImport({sourcePath, assetDir, mode, options, true});
}

std::vector<std::string>
PhAssetServer::importWouldReplace(const std::string &sourcePath,
                                  const std::string &assetDir,
                                  PhAssetMode mode) const {
  const PhAssetImporter *importer = importerFor(sourcePath);
  if (!importer || !PhFile::exists(sourcePath))
    return {};
  return importer->wouldReplace({sourcePath, assetDir, mode, {}, false});
}

PhImportResult PhAssetServer::runImport(const PhImportContext &context) {
  if (refuseReadOnly(context.targetDir, "import into"))
    return PhImportResult::failure();

  PhAssetImporter *importer = importerFor(context.sourcePath);
  if (!importer || !PhFile::exists(context.sourcePath))
    return PhImportResult::failure();

  PhImportResult result = importer->import(context);
  if (!result.succeeded)
    return PhImportResult::failure();

  // Identity belongs to the imported source, not to the descriptor filename.
  // A folder importer may move mug.png from mug.asset to mug.png.asset when it
  // discovers a same-stem scene. Preserve ids within the destination folder so
  // that repair does not break existing references -- and the overrides, which
  // are the user's edits to that same source.
  std::unordered_map<std::string, const PhAsset *> bySource;
  for (const auto &[path, asset] : _byPath) {
    const fs::path parent = pathFromString(path).parent_path();
    const std::string key =
        pathString(parent) + '\n' + canonicalPath(resolveSource(asset));
    bySource.emplace(key, &asset);
  }
  for (auto &imported : result.assets) {
    const fs::path parent =
        pathFromString(canonicalPath(imported.assetPath)).parent_path();
    const std::string key = pathString(parent) + '\n' +
                            canonicalPath(resolveSource(imported.asset));
    if (const auto existing = bySource.find(key); existing != bySource.end()) {
      // The asset to reveal is the one that keeps its id, not the new id the
      // importer made for it.
      if (result.mainAssetId == imported.asset.id)
        result.mainAssetId = existing->second->id;
      imported.asset.id = existing->second->id;
      imported.asset.overrides = existing->second->overrides;
      imported.asset.subresourceOverrides =
          existing->second->subresourceOverrides;
      imported.asset.origin = existing->second->origin;
    }
  }

  // Record what produced each asset so reimport can find the importer again,
  // then write and register them.
  std::vector<std::string> registered;
  for (auto &imported : result.assets) {
    imported.asset.importer = importer->name();
    imported.asset.importOptions = context.options;
    if (imported.asset.save(imported.assetPath)) {
      loadAsset(imported.assetPath);
      registered.push_back(imported.assetPath);
    }
  }

  if (!registered.empty())
    notifyChanged(registered);
  return result;
}

bool PhAssetServer::reimport(const std::string &assetPath) {
  if (refuseReadOnly(assetPath, "reimport"))
    return false;
  const PhAsset *existing = findByPath(assetPath);
  if (!existing)
    return false;
  const PhAsset previous = *existing;
  if (previous.importer.empty())
    return false; // internally authored: nothing to re-run

  const auto importerCalled = [this](std::string_view name) {
    PhAssetImporter *found = nullptr;
    for (const auto &candidate : _importers)
      if (candidate && candidate->name() == name)
        found = candidate.get();
    return found;
  };
  // Re-run against the file the asset already points at, in place.
  PhImportContext context;
  context.sourcePath = resolveSource(previous);
  PhAssetImporter *importer = importerCalled(previous.importer);
  // What came with a folder is one file of it, taken as any file is.
  if (importer &&
      !importer->canImport(PhImportProbe::forPath(context.sourcePath)))
    importer = importerCalled(PhFileAssetImporter().name());
  if (!importer)
    return false;

  context.targetDir =
      pathString(pathFromString(canonicalPath(assetPath)).parent_path());
  context.mode = previous.mode;
  context.options = previous.importOptions;
  if (!PhFile::exists(context.sourcePath))
    return false;

  PhImportResult result = importer->import(context);
  if (!result.succeeded || result.assets.empty())
    return false;

  // One source, one asset: this one, whatever it is called by now. The importer
  // names it after its file, which may be another asset's name.
  if (result.assets.size() == 1) {
    result.assets.front().assetPath = assetPath;
    result.assets.front().asset.originalName = previous.originalName;
  }
  // Keep the original id so every existing reference stays valid.
  std::vector<std::string> registered;
  for (auto &imported : result.assets) {
    if (imported.assetPath == previous.source ||
        canonicalPath(imported.assetPath) == canonicalPath(assetPath)) {
      imported.asset.id = previous.id;
      imported.asset.overrides = previous.overrides;
      imported.asset.subresourceOverrides = previous.subresourceOverrides;
      imported.asset.origin = previous.origin;
    }
    imported.asset.importer = importer->name();
    imported.asset.importOptions = previous.importOptions;
    if (!imported.asset.save(imported.assetPath))
      continue;
    loadAsset(imported.assetPath);
    registered.push_back(imported.assetPath);
    readOpenAgain(imported.asset);
  }
  notifyChanged(registered);
  return true;
}

void PhAssetServer::readOpenAgain(const PhAsset &asset) {
  PhResourceServer *rs = resourceServer();
  const auto open = rs ? rs->findById(asset.id) : nullptr;
  if (!open || isDocument(asset.typeName))
    return;
  // Of another type now (a plugin that knows the format was turned on): the
  // next to open it gets that.
  if (open->typeInfo() != PhTypeRegistry::findType(asset.typeName)) {
    rs->forget(asset.id);
    return;
  }
  // One that could not be read is not reloaded but loaded.
  if (open->loadStatus() == PhResourceStatus::Failed)
    open->requestLoad();
  else
    rs->queueReload(asset.id);
}

bool PhAssetServer::isReimportable(const std::string &assetPath) const {
  const PhAsset *asset = findByPath(assetPath);
  return asset && !asset->importer.empty() && !mountFor(assetPath) &&
         !isDocument(asset->typeName);
}

bool PhAssetServer::setOrigin(const std::string &assetPath,
                              const PhAssetOrigin &origin) {
  if (refuseReadOnly(assetPath, "say where it is from for"))
    return false;
  const auto known = _byPath.find(canonicalPath(assetPath));
  if (known == _byPath.end())
    return false;
  known->second.origin = origin;
  return known->second.save(known->first);
}

bool PhAssetServer::setOverride(const std::string &assetPath,
                                const std::string &property,
                                const PhArchive &value) {
  if (refuseReadOnly(assetPath, "change"))
    return false;
  const auto known = _byPath.find(canonicalPath(assetPath));
  // An asset with a data file of its own has its values there.
  if (known == _byPath.end() || known->second.mode == PhAssetMode::Internal)
    return false;
  PhAsset &asset = known->second;
  if (!asset.overrides.isObject())
    asset.overrides = PhArchive::object();
  asset.overrides[property] = value;
  std::shared_ptr<PhResource> open;
  {
    std::lock_guard lock(_baselineMutex);
    if (const auto it = _baselines.find(asset.id); it != _baselines.end())
      open = it->second.resource.lock();
  }
  if (open) {
    PhArchive one = PhArchive::object();
    one[property] = value;
    applyArchive(*open, one);
    _modifiedCheckOwed = true;
  }
  return asset.save(known->first);
}

bool PhAssetServer::createAsset(const std::string &typeName,
                                const std::string &assetPath,
                                const std::string &sourceExtension,
                                const std::string &variant) {
  if (refuseReadOnly(assetPath, "create an asset in"))
    return false;
  const std::string canonicalType = canonicalAssetTypeName(typeName);
  // A name no type answers to would make an asset nothing can open.
  const PhTypeInfo *createdType = PhTypeRegistry::findType(canonicalType);
  if (!createdType) {
    PH_LOG_WARN("PhAssetServer: no type called '{}' to create", typeName);
    return false;
  }
  if (!PhTypeRegistry::isOffered(createdType)) {
    PH_LOG_WARN("PhAssetServer: {} is {}'s, which this project does not use "
                "-- turn it on in Settings > Plugins",
                typeName, createdType->owner());
    return false;
  }
  // Nor would a type that is only what others have in common.
  const auto makes = [](const PhTypeInfo *type) {
    return !type->isAbstract() && !type->constructors().empty();
  };
  if (!makes(createdType)) {
    std::string kinds;
    for (const PhTypeInfo *kind : PhTypeRegistry::getAllDerivedTypes(
             PhTypeRegistry::findType(canonicalType)))
      if (makes(kind))
        kinds += (kinds.empty() ? "" : ", ") + kind->name();
    PH_LOG_WARN("PhAssetServer: a {} is made as one of its kinds: {}", typeName,
                kinds.empty() ? "none is here" : kinds);
    return false;
  }
  PhAsset asset;
  asset.id = PhAsset::generateId();
  asset.typeName = canonicalType;
  asset.mode = PhAssetMode::Internal;
  const fs::path resolvedAssetPath = PhFilePath::resolve(assetPath);
  asset.originalName =
      pathString(resolvedAssetPath.stem()); // base name, no ext

  const std::string extension =
      newDataExtension(canonicalType, sourceExtension);
  // No format claimed (a script with no language plugin loaded): a file of
  // some other kind would be an asset nothing can open.
  if (extension.empty()) {
    PH_LOG_WARN("PhAssetServer: nothing reads a new {} right now -- the "
                "plugin for its format may be turned off",
                canonicalType);
    return false;
  }
  const fs::path dataPath =
      fs::path(resolvedAssetPath).replace_extension(extension);
  for (const fs::path &path : {resolvedAssetPath, dataPath})
    if (pathExists(path)) {
      PH_LOG_WARN("PhAssetServer: cannot create '{}' -- '{}' is already there",
                  assetPath, pathString(path));
      return false;
    }
  asset.source = makeAssetSourcePath(pathString(dataPath));

  if (isSceneType(canonicalType)) {
    // An empty scene, written by its own type: each kind of scene keeps its
    // own format in a .scene.
    PhTypeInfo *sceneType = PhTypeRegistry::findType(canonicalType);
    auto scene =
        sceneType
            ? std::static_pointer_cast<PhScene>(sceneType->create().objectRef())
            : nullptr;
    // ⚠️ Stopped: the file says whether it was left running, and a scene's
    // own default is "running". Without this every new scene began playing
    // the moment it was first opened.
    if (scene)
      scene->setAutoStart(false);
    if (!scene || !scene->saveToFile(pathString(dataPath)))
      return false;
  } else if (createsSourceFile(canonicalType)) {
    // A format the user edits directly: the asset gets a real file of that
    // kind. Anything else could not be opened in another editor, watched for
    // changes, or imported by name.
    // Copy, not Internal: the file belongs to the project and dies with the
    // asset, exactly like an imported one.
    asset.mode = PhAssetMode::Copy;
    PhFile file(pathString(dataPath));
    if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
      return false;
    if (!file.write(sourceFileTemplate(canonicalType, extension.substr(1),
                                       asset.originalName, variant,
                                       pathString(dataPath.parent_path()))))
      return false;
  } else {
    // Instance-backed resource: its data is a sibling .res TOML, rewritten
    // from the live resource by saveAssets() on project save.
    if (!PhArchiveFile::write(pathString(dataPath), PhArchive::object(),
                              PhArchive::Format::TOML))
      return false;
  }

  if (!asset.save(assetPath))
    return false;
  if (!loadAsset(assetPath))
    return false;
  notifyChanged({assetPath});
  return true;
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
    PhTypeInfo *ti = PhTypeRegistry::findType(asset->typeName);
    if (!isSourceBackedResource(ti))
      continue; // scenes / unknown types are not preloaded as resources
    if (!ti->meta(PhMeta::Preload))
      continue;
    const std::string &id = asset->id;
    if (rs->isCreated(id))
      continue;
    const std::string source = resolveSource(*asset);
    trackResource(*asset, rs->createInternal(
                              id,
                              [this, ti, source, made = *asset]() {
                                auto resource = makeResource(ti, source);
                                adoptResource(made, resource);
                                return resource;
                              },
                              PhResourceLoad::IfRoom));
  }
}

std::unordered_map<std::string, PhAssetServer::AheadAsset>
PhAssetServer::aheadAssets() const {
  std::unordered_map<std::string, AheadAsset> ahead;
  for (const auto &[path, asset] : _byPath) {
    if (!asset.isValid())
      continue;
    AheadAsset each;
    each.type = PhTypeRegistry::findType(asset.typeName);
    each.source = resolveSource(asset);
    const std::string extension =
        pathString(pathFromString(each.source).extension());
    each.readsIds = isInstanceData(each.source) || extension == ".scene" ||
                    extension == ".prefab";
    each.opensAhead = !each.readsIds && isSourceBackedResource(each.type);
    each.opened = _openedAhead;
    if (each.readsIds || each.opensAhead)
      ahead.emplace(asset.id, std::move(each));
  }
  return ahead;
}

void PhAssetServer::openAhead(const std::string &id, const AheadAsset &asset,
                              PhResourceServer &resources) {
  auto resource = resources.createInternal(
      id, [&asset] { return makeResource(asset.type, asset.source); });
  if (auto *container = dynamic_cast<PhResourceContainer *>(resource.get()))
    container->publishInto(resources);
  if (resource)
    asset.opened->add(id);
}

void PhAssetServer::adoptOpenedAhead() {
  for (const std::string &id : _openedAhead->takeAll())
    openAssetById(id);
}

std::shared_ptr<PhResource>
PhAssetServer::makeResource(PhTypeInfo *type, const std::string &source) {
  return ::makeResource(type, source);
}

void PhAssetServer::setResourceServer(PhResourceServer *rs) {
  _resourceServer = rs;
}

PhResourceServer *PhAssetServer::resourceServer() const {
  return _resourceServer
             ? _resourceServer
             : PhEngine::instance().findSubsystem<PhResourceServer>();
}

std::shared_ptr<PhResource>
PhAssetServer::openAsset(const std::string &assetPath) {
  PhResourceServer *rs = resourceServer();
  const PhAsset *asset = findByPath(assetPath);
  if (!rs || !asset || !asset->isValid())
    return nullptr;

  PhTypeInfo *ti = PhTypeRegistry::findType(asset->typeName);
  if (!isSourceBackedResource(ti))
    return nullptr; // not source-backed (e.g. a scene) -- nothing to open

  const std::string source = resolveSource(*asset);
  auto resource =
      rs->createInternal(asset->id, [this, ti, source, made = *asset]() {
        auto resource = makeResource(ti, source);
        adoptResource(made, resource);
        return resource;
      });

  // Containers expose their subresources as first-class, stably-id'd resources
  // so they resolve/serialize like any other (e.g. imported model meshes).
  if (auto *container = dynamic_cast<PhResourceContainer *>(resource.get()))
    container->publishInto(*rs);
  trackResource(*asset, resource);
  return resource;
}

void PhAssetServer::adoptResource(const PhAsset &asset,
                                  const std::shared_ptr<PhResource> &resource) {
  if (!resource)
    return;
  SourceBaseline baseline;
  baseline.resource = resource;
  baseline.state = std::make_shared<const PhArchive>(editableState(*resource));
  // A .res holds the whole resource and has no overrides: what it says is
  // what was just read from it.
  baseline.instanceData = isInstanceData(resolveSource(asset));
  if (!baseline.instanceData)
    applyArchive(*resource, asset.overrides);
  std::lock_guard lock(_baselineMutex);
  _baselines[asset.id] = std::move(baseline);
}

// After publishing, so a subresource's references to its siblings are written
// by the global ids they will have when the overrides are read back.
void PhAssetServer::trackResource(const PhAsset &asset,
                                  const std::shared_ptr<PhResource> &resource) {
  if (!resource)
    return;
  bool adopted = false;
  {
    std::lock_guard lock(_baselineMutex);
    const auto it = _baselines.find(asset.id);
    adopted = it != _baselines.end() && it->second.resource.lock() == resource;
    if (adopted && (it->second.instanceData || it->second.subresourcesTracked))
      return;
  }
  if (!adopted)
    adoptResource(asset, resource);
  _modifiedCheckOwed = true;

  auto *container = dynamic_cast<PhResourceContainer *>(resource.get());
  std::unordered_map<std::string, std::shared_ptr<const PhArchive>>
      subresources;
  if (container) {
    for (const auto &entry : container->resourceEntries())
      if (entry.resource)
        subresources[entry.id] =
            std::make_shared<const PhArchive>(editableState(*entry.resource));
    if (asset.subresourceOverrides.isObject())
      for (const auto &[localId, overrides] :
           asset.subresourceOverrides.members())
        if (auto sub = container->findResource(localId))
          applyArchive(*sub, overrides);
  }

  std::lock_guard lock(_baselineMutex);
  SourceBaseline &baseline = _baselines[asset.id];
  baseline.subresources = std::move(subresources);
  baseline.subresourcesTracked = true;
}

void PhAssetServer::changeParts(PhResourceContainer &container,
                                const std::function<void()> &change) {
  SourceBaseline baseline;
  {
    std::lock_guard lock(_baselineMutex);
    const auto it = _baselines.find(container.id());
    if (it != _baselines.end() &&
        it->second.resource.lock().get() == &container)
      baseline = it->second;
  }
  // Not opened yet, or not by this server: no one has edited its parts.
  if (!baseline.subresourcesTracked) {
    change();
    return;
  }
  for (const auto &entry : container.resourceEntries()) {
    const auto base = baseline.subresources.find(entry.id);
    if (!entry.resource || base == baseline.subresources.end())
      continue;
    PhArchive edits =
        changedMembers(*base->second, editableState(*entry.resource));
    if (edits.isNull())
      continue;
    PhArchive before;
    for (const auto &[key, value] : edits.members())
      if (const PhArchive *was = base->second->find(key))
        before[key] = *was;
    applyArchive(*entry.resource, before);
    baseline.away[entry.id] = std::move(edits);
  }
  change();

  if (auto *rs = resourceServer())
    container.publishInto(*rs);
  const PhAsset *asset = findById(container.id());
  auto subresources = std::exchange(baseline.subresources, {});
  for (const auto &entry : container.resourceEntries()) {
    if (!entry.resource)
      continue;
    baseline.subresources[entry.id] =
        std::make_shared<const PhArchive>(editableState(*entry.resource));
    if (const auto edits = baseline.away.find(entry.id);
        edits != baseline.away.end()) {
      applyArchive(*entry.resource, edits->second);
      baseline.away.erase(edits);
    } else if (!subresources.contains(entry.id) && asset &&
               asset->subresourceOverrides.isObject()) {
      // It was not there when the others were given what is saved for them.
      if (const PhArchive *saved = asset->subresourceOverrides.find(entry.id))
        applyArchive(*entry.resource, *saved);
    }
  }
  _modifiedCheckOwed = true;
  std::lock_guard lock(_baselineMutex);
  _baselines[container.id()] = std::move(baseline);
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

std::string PhAssetServer::makeReferenceSourcePath(const std::string &path) {
  const fs::path absolutePath = fs::absolute(PhFilePath::resolve(path));
  const fs::path project = PhFilePath::projectRoot();
  if (project.empty())
    return pathString(absolutePath);
  // Compared as the file system has them: a short name (C:\Users\NAME~1) and
  // its long form are one folder.
  std::error_code error;
  fs::path file = fs::weakly_canonical(absolutePath, error);
  if (error)
    file = absolutePath.lexically_normal();
  fs::path root = fs::weakly_canonical(project, error);
  if (error)
    root = fs::absolute(project).lexically_normal();
  // The working tree: .git is a folder, or a file in a worktree or submodule.
  for (fs::path tree = root;; tree = tree.parent_path()) {
    if (fs::exists(tree / ".git", error)) {
      fs::path inside;
      if (!isPathInside(file, tree, inside))
        break;
      const fs::path relative = file.lexically_relative(root);
      if (relative.empty())
        break;
      return std::string(PhFilePath::ProjectPrefix) +
             genericPathString(relative);
    }
    if (!tree.has_relative_path())
      break; // the drive's root
  }
  return pathString(absolutePath);
}

std::vector<std::string> PhAssetServer::availableAssetTypes() const {
  std::vector<std::string> result;
  for (const char *baseName : {"Resource", "Scene"}) {
    PhTypeInfo *base = PhTypeRegistry::findType(baseName);
    if (!base)
      continue;
    for (PhTypeInfo *ti : PhTypeRegistry::getAllDerivedTypes(base)) {
      if (ti->isAbstract() || ti->constructorCount() == 0)
        continue;
      // File-backed types (extensions meta) come in through import, not
      // creation, unless a type explicitly supports internal authoring.
      if (!ti->meta(PhMeta::Extensions).empty() && !ti->meta(PhMeta::Creatable))
        continue;
      result.push_back(ti->name());
    }
  }
  std::ranges::sort(result);
  result.erase(std::ranges::unique(result).begin(), result.end());
  return result;
}

bool PhAssetServer::saveInstanceAsset(const std::string &assetPath) {
  PhResourceServer *rs = resourceServer();
  if (!rs)
    return false;
  // By the path the asset is known by, as every other lookup is: the one it
  // is asked for by may reach the same file another way -- through a symbolic
  // link, as everything under macOS's temporary directory does.
  const PhAsset *known = findByPath(assetPath);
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
  auto res = rs->findById(asset.id);
  if (!res)
    return false;
  auto *ti = res->typeInfo();
  if (!ti)
    return false;

  PhArchiveRefResolver resolver = PhAssetServer::referenceResolver();
  if (!PhArchiveFile::write(src,
                            PhReflectionArchive::save(res.get(), ti, &resolver),
                            PhArchive::Format::TOML))
    return false;
  // What the file holds now.
  {
    std::lock_guard lock(_baselineMutex);
    SourceBaseline &baseline = _baselines[asset.id];
    baseline.resource = res;
    baseline.instanceData = true;
    baseline.state = std::make_shared<const PhArchive>(editableState(*res));
  }
  _modifiedCheckOwed = true;
  return true;
}

struct PhAssetServer::PendingSave {
  bool modified = false;
  PhArchive overrides;
  PhArchive subresources;
};

PhAssetServer::PendingSave
PhAssetServer::pendingSave(const std::string &canonicalPath, bool forSaving) {
  PendingSave pending;
  const auto known = _byPath.find(canonicalPath);
  if (known == _byPath.end() || mountFor(known->first))
    return pending;
  const PhAsset &asset = known->second;

  SourceBaseline baseline;
  {
    std::lock_guard lock(_baselineMutex);
    const auto it = _baselines.find(asset.id);
    if (it == _baselines.end())
      return pending;
    baseline = it->second;
  }
  const auto resource = baseline.resource.lock();
  if (resource && forSaving &&
      resource->loadStatus() == PhResourceStatus::Loading)
    resource->waitLoaded(kLoadWait);
  if (!resource || resource->loadStatus() == PhResourceStatus::Loading)
    return pending;

  if (!baseline.state)
    return pending;
  if (baseline.instanceData) {
    pending.modified = asset.mode == PhAssetMode::Internal &&
                       !(editableState(*resource) == *baseline.state);
    return pending;
  }

  pending.overrides = changedMembers(*baseline.state, editableState(*resource));
  // Overrides of subresources the file no longer has are kept: the model may
  // be mid-way through being re-exported, and the next read may bring them
  // back.
  pending.subresources = asset.subresourceOverrides;
  if (auto *container = dynamic_cast<PhResourceContainer *>(resource.get()))
    for (const auto &entry : container->resourceEntries()) {
      const auto base = baseline.subresources.find(entry.id);
      if (!entry.resource || base == baseline.subresources.end() ||
          !base->second)
        continue;
      PhArchive changed =
          changedMembers(*base->second, editableState(*entry.resource));
      if (changed.isNull())
        pending.subresources.remove(entry.id);
      else
        pending.subresources[entry.id] = std::move(changed);
    }
  for (const auto &[localId, edits] : baseline.away)
    pending.subresources[localId] = edits;
  if (pending.subresources.isObject() && pending.subresources.size() == 0)
    pending.subresources = PhArchive();

  pending.modified =
      !holdsTheSame(pending.overrides, asset.overrides) ||
      !holdsTheSame(pending.subresources, asset.subresourceOverrides);
  return pending;
}

bool PhAssetServer::saveOverrides(const std::string &assetPath) {
  const auto known = _byPath.find(canonicalPath(assetPath));
  if (known == _byPath.end() || mountFor(known->first))
    return false;
  {
    std::lock_guard lock(_baselineMutex);
    const auto it = _baselines.find(known->second.id);
    if (it == _baselines.end() || it->second.instanceData ||
        it->second.resource.expired())
      return false;
  }
  PendingSave pending = pendingSave(known->first, /*forSaving=*/true);
  if (!pending.modified)
    return true;
  PhAsset &asset = known->second;
  asset.overrides = std::move(pending.overrides);
  asset.subresourceOverrides = std::move(pending.subresources);
  _modifiedCheckOwed = true;
  return asset.save(known->first);
}

void PhAssetServer::saveAssets() {
  for (auto &[path, asset] : _byPath) {
    saveInstanceAsset(path);
    saveOverrides(path);
  }
}

// The property revisions of the asset's open resource and its subresources,
// folded into one; 0 when nothing of it is open to compare.
uint64_t PhAssetServer::revisionsOf(const std::string &canonicalPath) {
  const auto known = _byPath.find(canonicalPath);
  if (known == _byPath.end())
    return 0;
  std::shared_ptr<PhResource> resource;
  {
    std::lock_guard lock(_baselineMutex);
    const auto it = _baselines.find(known->second.id);
    if (it == _baselines.end())
      return 0;
    resource = it->second.resource.lock();
  }
  if (!resource || resource->loadStatus() == PhResourceStatus::Loading)
    return 0;
  uint64_t folded = 1469598103934665603ull;
  const auto fold = [&folded](uint64_t value) {
    folded = (folded ^ value) * 1099511628211ull;
  };
  fold(reinterpret_cast<uintptr_t>(resource.get()));
  fold(resource->propertyRevision());
  if (auto *container = dynamic_cast<PhResourceContainer *>(resource.get()))
    for (const auto &entry : container->resourceEntries())
      if (entry.resource) {
        fold(reinterpret_cast<uintptr_t>(entry.resource.get()));
        fold(entry.resource->propertyRevision());
      }
  return folded ? folded : 1;
}

// Saving a model whose clips are baked keys means saving hundreds of thousands
// of archive nodes: every second, that was tens of milliseconds of the GUI
// thread and a hundred megabytes allocated and dropped. An asset is compared
// again when its resources say they changed, or after a while for the edits
// that do not say so (a remote tool or a script setting a property directly).
// What a save writes is always compared afresh (pendingSave).
bool PhAssetServer::sweepFindsModified(const std::string &canonicalPath,
                                       uint64_t nowNs) {
  constexpr uint64_t kRecheckNs = 10'000'000'000;
  const uint64_t revisions = revisionsOf(canonicalPath);
  if (revisions == 0) {
    _sweepMemo.erase(canonicalPath);
    return pendingSave(canonicalPath).modified;
  }
  if (const auto memo = _sweepMemo.find(canonicalPath);
      memo != _sweepMemo.end() && memo->second.revisions == revisions &&
      nowNs - memo->second.checkedNs < kRecheckNs)
    return memo->second.modified;
  const bool modified = pendingSave(canonicalPath).modified;
  _sweepMemo[canonicalPath] = {revisions, nowNs, modified};
  return modified;
}

bool PhAssetServer::isAssetModified(const std::string &assetPath) {
  return pendingSave(canonicalPath(assetPath)).modified;
}

std::vector<std::string> PhAssetServer::modifiedAssets() {
  std::vector<std::string> result;
  for (const auto &[path, asset] : _byPath)
    if (pendingSave(path).modified)
      result.push_back(path);
  std::ranges::sort(result);
  return result;
}

PhSignal<PhAssetModifiedEvent> &PhAssetServer::modifiedChanged() {
  return _modifiedChanged;
}

PhSignal<PhAssetsChangedEvent> &PhAssetServer::changed() { return _changed; }

void PhAssetServer::notifyChanged(const std::vector<std::string> &paths) {
  _changed.notify({paths});
}

void PhAssetServer::notifyMoved(const std::string &from,
                                const std::string &to) {
  _changed.notify({{from, to}, true});
}

void PhAssetServer::update() {
  // No one to tell: nothing is worth comparing every asset for.
  if (_modifiedChanged.empty()) {
    _modifiedListened = false;
    return;
  }
  if (!std::exchange(_modifiedListened, true))
    _modifiedCheckOwed = true;

  // Most edits are commands; it is the moment to look again.
  if (_historyCallback == 0)
    if (auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>())
      _historyCallback = commands->historyChanged().connect(
          [this](const PhHistoryChangedEvent &) {
            _modifiedCheckOwed = true;
            PhEngine::instance().wake();
          });

  const auto nowNs = static_cast<uint64_t>(PhHostClock::now());
  constexpr uint64_t kSweepNs = 1'000'000'000;
  const bool owed = _modifiedCheckOwed.exchange(false);
  if (!owed && nowNs - _lastModifiedCheckNs < kSweepNs)
    return;
  _lastModifiedCheckNs = nowNs;

  // Something was done through the commands (which set properties without
  // telling the resource) or the set of assets changed: look at everything.
  if (owed)
    _sweepMemo.clear();
  std::set<std::string> now;
  for (const auto &[path, asset] : _byPath)
    if (sweepFindsModified(path, nowNs))
      now.insert(path);

  std::vector<std::pair<std::string, bool>> changes;
  {
    std::lock_guard lock(_modifiedMutex);
    for (const auto &path : now)
      if (!_modifiedAssets.contains(path))
        changes.emplace_back(path, true);
    for (const auto &path : _modifiedAssets)
      if (!now.contains(path))
        changes.emplace_back(path, false);
    _modifiedAssets = std::move(now);
  }
  for (const auto &[path, modified] : changes)
    _modifiedChanged.notify({path, modified});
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
  if (const PhAsset *asset = findByPath(assetPath)) {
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
    // Kept with its asset when it cannot go: left alone it is a file nothing
    // in the project names.
    const LoadsPaused paused(openResources(resourceServer(), {id}));
    if (PhFile::exists(src) && !PhFile::moveToTrash(src)) {
      PH_LOG_WARN("PhAssetServer: cannot delete '{}' -- '{}' may be in use",
                  assetPath, src);
      return false;
    }
  }
  // A script asset also defined types. Told after the file is gone, so a
  // language that recompiles the project does it without the deleted script.
  // Asked of every asset rather than only the ones that look like scripts: the
  // scripting server answers by whether it loaded a module from this id, which
  // is the fact that matters and the only one it can be wrong about.
  if (!id.empty())
    if (auto *scripting =
            PhEngine::instance().findSubsystem<PhScriptingServer>())
      scripting->forgetScriptAsset(id);
  unloadAsset(assetPath);
  if (!PhFile::moveToTrash(assetPath))
    return false;
  notifyChanged({assetPath});
  return true;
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
  const PhAsset *asset = findByPath(assetPath);
  if (!asset)
    return false;
  const fs::path resolved = pathFromString(PhFile::resolvePath(assetPath));
  const fs::path dir = resolved.parent_path();

  const std::string newAssetPath =
      pathString(dir / PhFilePath::fromUtf8(newBaseName + ".asset"));

  PhAsset updated = *asset;
  std::string data;
  std::string newData;
  if (!asset->source.empty()) {
    updated.originalName = newBaseName; // base name; extension is in source

    // Only a project-owned data file follows the rename; a reference asset just
    // takes the new display name and keeps pointing at the external file.
    data = PhFile::resolvePath(asset->source);
    if (asset->ownsSource() && PhFile::exists(data)) {
      const fs::path dataPath = pathFromString(data);
      const std::string newName =
          newBaseName + pathString(dataPath.extension());
      newData =
          pathString(dataPath.parent_path() / PhFilePath::fromUtf8(newName));
    }
  }

  // Renaming a file onto another replaces it, and that one would be gone.
  for (const auto &[from, to] :
       {std::pair{data, newData}, std::pair{assetPath, newAssetPath}})
    if (!to.empty() &&
        isTakenByAnother(pathFromString(to), PhFilePath::resolve(from))) {
      PH_LOG_WARN("PhAssetServer: cannot rename '{}' -- '{}' is already there",
                  assetPath, to);
      return false;
    }

  // Both or neither: an asset and its data keep one name.
  std::optional<LoadsPaused> paused;
  if (!newData.empty())
    paused.emplace(openResources(resourceServer(), {updated.id}));
  if (!newData.empty() && !PhFile::rename(data, newData)) {
    warnNotMoved(data, newData);
    return false;
  }
  if (!PhFile::rename(assetPath, newAssetPath)) {
    warnNotMoved(assetPath, newAssetPath);
    if (!newData.empty())
      PhFile::rename(newData, data);
    return false;
  }
  relocate(assetPath, newAssetPath, updated, newData);
  paused.reset();
  if (!findByPath(newAssetPath))
    return false;
  notifyMoved(assetPath, newAssetPath);
  return true;
}

std::string
PhAssetServer::uniqueAssetBaseName(const std::string &dir,
                                   const std::string &baseName,
                                   const std::string &excludePath) const {
  std::vector<std::string> extensions{".asset"};
  std::vector<fs::path> own;
  if (!excludePath.empty()) {
    own.push_back(PhFilePath::resolve(excludePath));
    if (const PhAsset *asset = findByPath(excludePath);
        asset && !asset->source.empty() && asset->ownsSource()) {
      own.push_back(PhFilePath::resolve(asset->source));
      extensions.push_back(pathString(own.back().extension()));
    }
  }
  return freeBaseName(PhFilePath::resolve(dir), baseName, extensions, own);
}

std::string PhAssetServer::uniqueNewAssetName(
    const std::string &typeName, const std::string &dir,
    const std::string &baseName, const std::string &sourceExtension) const {
  std::vector<std::string> extensions{".asset"};
  if (std::string data =
          newDataExtension(canonicalAssetTypeName(typeName), sourceExtension);
      !data.empty())
    extensions.push_back(std::move(data));
  return freeBaseName(PhFilePath::resolve(dir), baseName, extensions);
}

bool PhAssetServer::createFolder(const std::string &parentDir,
                                 const std::string &name) {
  if (refuseReadOnly(parentDir, "create a folder in"))
    return false;
  const fs::path target =
      PhFilePath::resolve(parentDir) / PhFilePath::fromUtf8(name);
  if (!PhFile::makeDir(pathString(target)))
    return false;
  notifyChanged({pathString(target)});
  return true;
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
  if (auto *scripting = PhEngine::instance().findSubsystem<PhScriptingServer>())
    for (const std::string &id : containedIds)
      scripting->forgetScriptAsset(id);
  for (const std::string &p : contained)
    unloadAsset(p);
  {
    const LoadsPaused paused(openResources(resourceServer(), containedIds));
    if (!PhFile::moveToTrash(dirPath))
      return false;
  }
  notifyChanged({dirPath});
  return true;
}

bool PhAssetServer::renameFolder(const std::string &dirPath,
                                 const std::string &newName) {
  if (refuseReadOnly(dirPath, "rename the folder"))
    return false;
  // A move that stays in the same parent. Re-reading the .asset files under
  // the new name is not enough: a project-owned file is named from the assets
  // root ("assets://<folder>/x.png"), so what each asset inside calls its data
  // has to follow the folder too.
  const fs::path source = pathFromString(canonicalPath(dirPath));
  const fs::path newDir = source.parent_path() / PhFilePath::fromUtf8(newName);
  if (isTakenByAnother(newDir, source))
    return false;
  if (moveFolder(pathString(source), pathString(newDir)).empty())
    return false;
  // Picks up any .asset in there the registry did not know yet. moveFolder
  // told of the move.
  scanDirectory(pathString(newDir));
  return true;
}

std::string PhAssetServer::copy(const std::string &path,
                                const std::string &destDir) {
  if (refuseReadOnly(destDir, "paste into"))
    return {};
  const fs::path dir = PhFilePath::resolve(destDir);
  const fs::path source = PhFilePath::resolve(path);
  std::error_code ec;
  if (!fs::is_directory(dir, ec))
    return {};
  if (fs::is_directory(source, ec))
    return copyFolder(path, destDir);
  // A container's subresource is part of a file, not one of its own.
  if (!fs::is_regular_file(source, ec))
    return {};
  if (source.extension() == ".asset")
    return copyAsset(path, destDir);

  const fs::path target =
      freePath(dir, pathString(source.stem()), pathString(source.extension()));
  return PhFile::copy(pathString(source), pathString(target), false)
             ? pathString(target)
             : std::string{};
}

std::string PhAssetServer::copyAsset(const std::string &assetPath,
                                     const std::string &destDir) {
  // Only an asset this server knows. One read straight off the disk names its
  // project data through assets://, which resolves against whichever project
  // is open now -- not necessarily the one it came from.
  const PhAsset *known = findByPath(assetPath);
  if (!known)
    return {};
  const PhAsset original = *known;
  const fs::path dir = PhFilePath::resolve(destDir);
  const std::string stem = pathString(PhFilePath::resolve(assetPath).stem());

  PhAsset copy = original;
  copy.id = PhAsset::generateId();

  // A project-owned data file is copied with its asset. A reference's stays
  // where it is, and the copy points at it the way the original does.
  const bool ownsData = original.ownsSource();
  const fs::path data = pathFromString(resolveSource(original));
  std::error_code ec;
  if (ownsData && !fs::is_regular_file(data, ec))
    return {};

  // A script's class is named after its asset and is unique across the
  // project, so the copy's class follows the copy's name. Left alone, both
  // files would declare the same type and the second would fail to load.
  auto *scripting = PhEngine::instance().findSubsystem<PhScriptingServer>();
  std::string oldClass;
  if (ownsData && scripting &&
      PhTypeRegistry::isDerivedFrom(original.typeName, "ScriptResource"))
    oldClass = scripting->classFollowingAsset(
        std::dynamic_pointer_cast<PhScriptResource>(openAsset(assetPath)),
        original.originalName.empty() ? stem : original.originalName);

  // The first name whose .asset, data file and class are all free. Under the
  // original's own name (a paste into another folder) the data file keeps its
  // name too, so the files that name it -- a model's material library, say --
  // still find it; renamed, it is named the way renameAsset names it.
  fs::path assetDest;
  fs::path dataDest;
  std::string newClass;
  for (int n = 0;; ++n) {
    if (n > 9999)
      return {};
    const std::string base = n == 0 ? stem : stem + " " + std::to_string(n);
    assetDest = dir / PhFilePath::fromUtf8(base + ".asset");
    if (pathExists(assetDest))
      continue;
    if (ownsData) {
      dataDest =
          n == 0
              ? dir / data.filename()
              : dir / PhFilePath::fromUtf8(base + pathString(data.extension()));
      if (pathExists(dataDest))
        continue;
    }
    if (!oldClass.empty()) {
      newClass = PhScriptNaming::classIdentifier(base);
      if (!PhScriptType::nameConflict(newClass, "asset:" + copy.id).empty())
        continue;
    }
    if (n > 0)
      copy.originalName = base;
    break;
  }

  if (ownsData) {
    const std::string from = pathString(data);
    const std::string to = pathString(dataDest);
    PhResourceServer *rs = resourceServer();
    const auto live =
        rs && isInstanceData(from) ? rs->findById(original.id) : nullptr;
    bool written = false;
    if (isSceneType(original.typeName)) {
      // Every object in a scene carries an id unique across everything open;
      // a copy holding the original's would collide with it once both are.
      const PhArchive::Format format = sceneFileFormat(from);
      if (std::optional<PhArchive> scene = PhArchiveFile::read(from, format)) {
        PhIdRemap::freshen(*scene);
        written = PhArchiveFile::write(to, std::move(*scene), format);
      }
    } else if (live && live->typeInfo()) {
      // The resource as it is now, which is what the Property panel shows --
      // not as it was when the project was last saved.
      PhArchiveRefResolver resolver = referenceResolver();
      written = PhArchiveFile::write(
          to,
          PhReflectionArchive::save(live.get(), live->typeInfo(), &resolver),
          PhArchive::Format::TOML);
    } else if (!oldClass.empty() && newClass != oldClass) {
      PhFile in(from);
      if (in.open(PhFile::ReadOnly | PhFile::Text)) {
        const std::string code =
            scripting->renameClassInCode(scripting->getLanguageForPath(from),
                                         in.readAll(), oldClass, newClass);
        in.close();
        PhFile out(to);
        written =
            out.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text) &&
            out.write(code);
      }
    } else {
      written = PhFile::copy(from, to, false);
    }
    if (!written)
      return {};
    copy.source = makeAssetSourcePath(to);
  }

  const std::string target = pathString(assetDest);
  if (!copy.save(target) || !loadAsset(target)) {
    if (ownsData)
      PhFile::remove(pathString(dataDest));
    PhFile::remove(target);
    return {};
  }
  notifyChanged({target});
  return target;
}

std::string PhAssetServer::copyFolder(const std::string &dirPath,
                                      const std::string &destDir) {
  const fs::path source = pathFromString(canonicalPath(dirPath));
  const fs::path dir = pathFromString(canonicalPath(destDir));
  // Into itself, it would go on copying the copy as it was being made.
  fs::path relative;
  if (dir == source || isPathInside(dir, source, relative)) {
    PH_LOG_WARN("PhAssetServer: cannot copy '{}' into itself", dirPath);
    return {};
  }
  const fs::path target = freePath(dir, pathString(source.filename()), {});
  if (!PhFile::makeDir(pathString(target)))
    return {};

  // The data a folder's assets own comes along with each asset; copied again
  // on its own, it would be there twice.
  std::unordered_set<std::string> owned;
  for (const PhAsset *asset : getAssetsInDirectory(pathString(source)))
    if (asset->ownsSource())
      owned.insert(canonicalPath(resolveSource(*asset)));

  std::error_code ec;
  for (const auto &entry : fs::directory_iterator(source, ec)) {
    const fs::path &path = entry.path();
    const std::string from = pathString(path);
    std::error_code kind;
    if (entry.is_directory(kind)) {
      copyFolder(from, pathString(target));
    } else if (path.extension() == ".asset") {
      if (copyAsset(from, pathString(target)).empty())
        PH_LOG_WARN("PhAssetServer: '{}' was not copied", from);
    } else if (!owned.contains(canonicalPath(from))) {
      PhFile::copy(from, pathString(target / path.filename()), false);
    }
  }
  return pathString(target);
}

std::string PhAssetServer::move(const std::string &path,
                                const std::string &destDir) {
  if (refuseReadOnly(path, "move") || refuseReadOnly(destDir, "move into"))
    return {};
  const fs::path dir = pathFromString(canonicalPath(destDir));
  const fs::path source = pathFromString(canonicalPath(path));
  std::error_code ec;
  if (!fs::is_directory(dir, ec))
    return {};
  if (source.parent_path() == dir)
    return path;
  const fs::path target = dir / source.filename();
  if (pathExists(target)) {
    PH_LOG_WARN("PhAssetServer: cannot move '{}' -- '{}' is already there",
                path, pathString(target));
    return {};
  }
  if (fs::is_directory(source, ec))
    return moveFolder(pathString(source), pathString(target));
  // A container's subresource is part of a file, not one of its own.
  if (!fs::is_regular_file(source, ec))
    return {};
  if (source.extension() == ".asset")
    return moveAsset(pathString(source), pathString(target));
  return PhFile::rename(pathString(source), pathString(target))
             ? pathString(target)
             : std::string{};
}

std::string PhAssetServer::moveAsset(const std::string &assetPath,
                                     const std::string &target) {
  const PhAsset *known = findByPath(assetPath);
  if (!known)
    return {};
  const PhAsset asset = *known;
  const fs::path from = pathFromString(assetPath);
  const fs::path to = pathFromString(target);

  // The data file beside it is the asset's own and goes with it. One kept
  // elsewhere stays where it is; the asset still names it.
  fs::path data;
  fs::path newData;
  if (asset.ownsSource()) {
    data = pathFromString(canonicalPath(resolveSource(asset)));
    if (data.parent_path() == from.parent_path()) {
      newData = to.parent_path() / data.filename();
      if (pathExists(newData)) {
        PH_LOG_WARN("PhAssetServer: cannot move '{}' -- '{}' is already there",
                    assetPath, pathString(newData));
        return {};
      }
    }
  }

  std::optional<LoadsPaused> paused;
  if (!newData.empty())
    paused.emplace(openResources(resourceServer(), {asset.id}));
  if (!newData.empty() &&
      !PhFile::rename(pathString(data), pathString(newData))) {
    warnNotMoved(pathString(data), pathString(newData));
    return {};
  }
  if (!PhFile::rename(assetPath, target)) {
    warnNotMoved(assetPath, target);
    if (!newData.empty()) // put it back rather than split the pair
      PhFile::rename(pathString(newData), pathString(data));
    return {};
  }
  relocate(assetPath, target, asset, pathString(newData));
  paused.reset();
  notifyMoved(assetPath, target);
  return target;
}

std::string PhAssetServer::moveFolder(const std::string &dirPath,
                                      const std::string &target) {
  const fs::path source = pathFromString(dirPath);
  const fs::path to = pathFromString(target);
  // Into itself, there is nowhere for it to go.
  fs::path relative;
  if (to.parent_path() == source ||
      isPathInside(to.parent_path(), source, relative)) {
    PH_LOG_WARN("PhAssetServer: cannot move '{}' into itself", dirPath);
    return {};
  }

  // Taken before the move, while the registry's paths still exist.
  std::vector<std::pair<std::string, PhAsset>> contained;
  std::vector<std::string> containedIds;
  for (const auto &[path, asset] : _byPath)
    if (isPathInside(pathFromString(path), source, relative)) {
      contained.emplace_back(path, asset);
      containedIds.push_back(asset.id);
    }

  std::optional<LoadsPaused> paused(
      std::in_place, openResources(resourceServer(), containedIds));
  if (!PhFile::rename(dirPath, target)) {
    warnNotMoved(dirPath, target);
    return {};
  }

  // Each asset follows the folder. Its data does too when the data was in the
  // folder -- and since a project-owned file is named from the assets root, not
  // from its .asset, the name it is known by has to be rewritten.
  for (const auto &[path, asset] : contained) {
    fs::path relativeAsset;
    isPathInside(pathFromString(path), source, relativeAsset);
    std::string newData;
    fs::path relativeData;
    if (asset.ownsSource() &&
        isPathInside(pathFromString(canonicalPath(resolveSource(asset))),
                     source, relativeData))
      newData = pathString(to / relativeData);
    relocate(path, pathString(to / relativeAsset), asset, newData);
  }
  paused.reset();
  notifyMoved(dirPath, target);
  return target;
}

// Where the file is now is not an edit: what moving changes on the resource
// goes into its baseline, so the next save does not record it as one -- a
// recorded path would point at the old place after the next move.
void PhAssetServer::followSourceMove(const std::string &assetId,
                                     PhResource &resource,
                                     const std::string &newPath) {
  // One that took too long to be waited for looks for it at its old place.
  if (resource.loadStatus() == PhResourceStatus::Loading)
    resource.waitLoaded(kLoadWait);
  const PhArchive before = editableState(resource);
  resource.sourceMoved(newPath);
  const PhArchive moved = changedMembers(before, editableState(resource));
  std::lock_guard lock(_baselineMutex);
  if (auto it = _baselines.find(assetId);
      it != _baselines.end() && it->second.state && moved.isObject())
    it->second.state = withMembers(*it->second.state, moved);
  if (resource.loadStatus() == PhResourceStatus::Failed)
    resource.requestLoad();
}

void PhAssetServer::reviveAbsentValues() {
  const PhArchiveRefResolver refs = referenceResolver();
  size_t revived = 0;
  // An object says more than the file had of it (what the file left at its
  // default), so what it is saved as differs. That goes where the value came
  // from: the asset's overrides, or what its source is compared against.
  const auto revive = [&](PhResource &resource, PhArchive *overrides,
                          std::shared_ptr<const PhArchive> state) {
    if (!PhReflectionArchive::keepsAbsentValues(resource))
      return state;
    const PhArchive before = editableState(resource);
    revived += PhReflectionArchive::reviveAbsentValues(resource, &refs);
    PhArchive changed = changedMembers(before, editableState(resource));
    if (!changed.isObject())
      return state;
    if (overrides && overrides->isObject())
      for (auto &[key, value] : overrides->members())
        if (const PhArchive *now = changed.find(key)) {
          value = *now;
          changed.remove(key);
        }
    return state ? withMembers(*state, changed) : state;
  };

  for (auto &[path, asset] : _byPath) {
    SourceBaseline baseline;
    {
      std::lock_guard lock(_baselineMutex);
      const auto it = _baselines.find(asset.id);
      if (it == _baselines.end())
        continue;
      baseline = it->second;
    }
    const auto resource = baseline.resource.lock();
    if (!resource)
      continue;
    const size_t already = revived;
    baseline.state =
        revive(*resource, baseline.instanceData ? nullptr : &asset.overrides,
               baseline.state);
    if (auto *container = dynamic_cast<PhResourceContainer *>(resource.get()))
      for (const auto &entry : container->resourceEntries()) {
        const auto base = baseline.subresources.find(entry.id);
        if (!entry.resource || base == baseline.subresources.end())
          continue;
        PhArchive *overrides = asset.subresourceOverrides.has(entry.id)
                                   ? &asset.subresourceOverrides[entry.id]
                                   : nullptr;
        base->second = revive(*entry.resource, overrides, base->second);
      }
    if (revived == already)
      continue;
    std::lock_guard lock(_baselineMutex);
    _baselines[asset.id] = std::move(baseline);
  }
  if (revived == 0)
    return;
  _modifiedCheckOwed = true;
  PH_LOG_INFO("Assets: {} value(s) of a plugin just turned on are back",
              revived);
}

void PhAssetServer::relocate(const std::string &oldPath,
                             const std::string &newPath, PhAsset asset,
                             const std::string &newData) {
  if (!newData.empty()) {
    asset.source = makeAssetSourcePath(newData);
    // An open resource keeps its identity across the move, so loadAsset below
    // hands back the cached object -- it has to be told where its file went.
    // Without this the next save writes the file back at its old place, which
    // looks exactly like the move never happened. Instance data was never
    // handed to the resource, so there is nothing for it to follow.
    if (PhResourceServer *rs = resourceServer(); rs && !isInstanceData(newData))
      if (auto resource = rs->findById(asset.id))
        followSourceMove(asset.id, *resource, newData);
  }
  unloadAsset(oldPath);
  asset.save(newPath);
  loadAsset(newPath);
}

PH_REGISTRATION {
  PhType<PhAssetModifiedEvent>("AssetModifiedEvent")
      .module("Asset")
      .constructor<>()
      .property("assetPath", &PhAssetModifiedEvent::assetPath)
      .property("modified", &PhAssetModifiedEvent::modified);
  PhType<PhAssetsChangedEvent>("AssetsChangedEvent")
      .module("Asset")
      .constructor<>()
      .property("paths", &PhAssetsChangedEvent::paths)
      .meta(PhMeta::Description,
            "The paths touched: old and new for a rename or a move")
      .property("moved", &PhAssetsChangedEvent::moved)
      .meta(PhMeta::Description,
            "Whether something went from the first path to the second");

  PhType<PhAssetServer>("AssetServer")
      .module("Asset")
      .base<PhSubsystem>()
      .signal("modifiedChanged", &PhAssetServer::modifiedChanged)
      .signal("changed", &PhAssetServer::changed)
      .method("allAssets", &PhAssetServer::allAssets)
      .meta(PhMeta::ReadOnly)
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
      .meta(PhMeta::ReadOnly)
      .params({"id"})
      .method("assetByPath", &PhAssetServer::assetByPath)
      .meta(PhMeta::ReadOnly)
      .params({"assetPath"})
      .method("assetPaths", &PhAssetServer::assetPaths)
      .meta(PhMeta::ReadOnly)
      .method("assetPathsOfType", &PhAssetServer::assetPathsOfType)
      .meta(PhMeta::ReadOnly)
      .params({"typeName"})
      .method("canImport", &PhAssetServer::canImport)
      .meta(PhMeta::ReadOnly)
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
      .params({"typeName", "assetPath", "sourceExtension", "variant"})
      .meta(PhMeta::Description,
            "Make an asset of a type at assetPath (.asset). variant: for a "
            "script the engine type its class extends (\"Component3d\"); "
            "empty is the plain one.")
      .method("deleteAsset", &PhAssetServer::deleteAsset)
      .params({"assetPath"})
      .method("renameAsset", &PhAssetServer::renameAsset)
      .params({"assetPath", "newBaseName"})
      .method("openAsset", &PhAssetServer::openAsset)
      .params({"assetPath"})
      .method("openAssetById", &PhAssetServer::openAssetById)
      .params({"id"})
      .method("preloadAll", &PhAssetServer::preloadAll)
      .method("saveOverrides", &PhAssetServer::saveOverrides)
      .params({"assetPath"})
      .method("saveAssets", &PhAssetServer::saveAssets)
      .method("isAssetModified", &PhAssetServer::isAssetModified)
      .meta(PhMeta::ReadOnly)
      .params({"assetPath"})
      .meta(PhMeta::Description,
            "Whether saving an opened asset would write anything: a resource "
            "made in the project (.res) that no longer holds what its file "
            "does, or an imported one whose edits differ from the overrides "
            "its .asset keeps.")
      .method("modifiedAssets", &PhAssetServer::modifiedAssets)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The paths of the opened assets that saveAssets would write (see "
            "isAssetModified).")
      .method("update", &PhAssetServer::update)
      .meta(PhMeta::Internal)
      .method("availableAssetTypes", &PhAssetServer::availableAssetTypes)
      .meta(PhMeta::ReadOnly)
      .method("createFolder", &PhAssetServer::createFolder)
      .params({"parentDir", "name"})
      .method("deleteFolder", &PhAssetServer::deleteFolder)
      .params({"dirPath"})
      .method("renameFolder", &PhAssetServer::renameFolder)
      .params({"dirPath", "newName"})
      .typeMeta(PhMeta::Description,
                "Asset import and file management operations");
}
