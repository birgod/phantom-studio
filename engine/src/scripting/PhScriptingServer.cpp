#include "scripting/PhScriptingServer.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "asset/PhAssetTypeDesc.hpp"
#include "core/PhLog.hpp"
#include "core/PhProvided.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/script/PhScriptResource.hpp"
#include "scripting/PhScriptDomain.hpp"
#include "scripting/PhScriptHost.hpp"
#include "scripting/PhScriptInstance.hpp"
#include "scripting/PhScriptNaming.hpp"
#include "scripting/PhScriptType.hpp"
#include "scripting/PhScriptingLanguage.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <format>
#include <mutex>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace {
std::string normalizeExtension(std::string extension) {
  if (extension.empty())
    return {};
  if (extension.front() != '.')
    extension.insert(extension.begin(), '.');
  std::ranges::transform(extension, extension.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
  return extension;
}

// Make PhScriptResource claim what the registered languages can actually run.
//
// The asset layer reads these two off the type: the extension a New Script gets
// and the filter the file picker offers. Recomputing them from the live
// backends is what keeps a plugin's language from being a second-class one that
// cannot be created from the asset browser.
void refreshScriptAssetExtensions(
    const std::unordered_map<std::string, std::weak_ptr<PhScriptingLanguage>>
        &backends) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("ScriptResource");
  if (!type)
    return;

  std::vector<std::string> extensions;
  for (const auto &[name, backend] : backends) {
    auto locked = backend.lock();
    if (!locked)
      continue;
    for (std::string claimed : locked->getExtensions()) {
      claimed = normalizeExtension(claimed).substr(1); // stored without the dot
      if (!claimed.empty() &&
          std::ranges::find(extensions, claimed) == extensions.end())
        extensions.push_back(claimed);
    }
  }
  // The extensions the type declared itself keep their place at the front, and
  // the rest follow in a fixed order. Two reasons: a New Script must not change
  // language because a plugin loaded, and plugin load order must not decide it
  // either.
  static const std::vector<std::string> declared = [type] {
    std::vector<std::string> initial;
    std::string field = type->metaString(PhMeta::Extensions);
    for (size_t start = 0; start < field.size();) {
      const size_t end = field.find(' ', start);
      if (end != start)
        initial.push_back(field.substr(start, end - start));
      if (end == std::string::npos)
        break;
      start = end + 1;
    }
    return initial;
  }();

  std::ranges::sort(extensions);
  std::ranges::stable_sort(
      extensions, [](const std::string &a, const std::string &b) {
        const auto rank = [](const std::string &extension) {
          const auto it = std::ranges::find(declared, extension);
          return it == declared.end() ? declared.size()
                                      : size_t(it - declared.begin());
        };
        return rank(a) < rank(b);
      });

  std::string joined;
  std::string filter;
  for (const std::string &extension : extensions) {
    if (!joined.empty()) {
      joined += ' ';
      filter += ' ';
    }
    joined += extension;
    filter += "*." + extension;
  }

  type->addMetadata(PhMeta::Extensions, joined);
  if (PhPropertyInfo *property = type->getProperty("sourcePath"))
    property->addMetadata(PhMeta::PathFilter, "Scripts (" + filter + ")");
  // Both the descriptors and the extension lookup cached the old list.
  PhAssetTypes::invalidate();
}
} // namespace

struct PhScriptingServer::Impl {
  std::unordered_map<std::string, std::weak_ptr<PhScriptingLanguage>>
      languageBackends;
  // One domain per language, created on first use and kept for the session.
  std::unordered_map<std::string, std::shared_ptr<PhScriptDomain>> domains;
  // Which language owns a module, so unloading needs only the module id.
  std::unordered_map<std::string, std::string> moduleLanguages;
  // Where each module came from, to map a file event back to a module.
  std::unordered_map<std::string, std::string> modulePaths;
  PhFileWatcher watcher;
  std::mutex reloadMutex;
  std::unordered_set<std::string> pendingReloads;
  // The last complaint per module, so scriptDiagnostic() can answer "why was
  // that list empty" for any script.
  std::unordered_map<std::string, std::string> lastDiagnostics;
  // What was last said about a compile, so the same complaint is not repeated
  // on every expand of the asset browser: keyed per module for an interpreter,
  // per language for a compiler (which builds the whole project at once).
  std::unordered_map<std::string, std::string> lastReportedOutcome;
  // The source each module was last loaded from. What tells a recompile -- the
  // author changed the file and it was built again -- from a load, which is
  // every start-up and every time a panel asks a script what it declares.
  std::unordered_map<std::string, size_t> lastSourceHash;
  size_t reloadedModuleCount = 0;
  bool initialized = false;

  std::string getLanguageForExtension(const std::string &extension) const;
  std::vector<PhScriptLanguageInfo> getRegisteredLanguageInfos() const;
};

PhScriptingServer::PhScriptingServer() : _impl(std::make_unique<Impl>()) {}

PhScriptingServer::~PhScriptingServer() = default;

bool PhScriptingServer::initialize() {
  if (_impl->initialized)
    return false;
  _impl->initialized = true;
  return true;
}

void PhScriptingServer::finalize() {
  if (!_impl->initialized)
    return;
  _impl->languageBackends.clear();
  _impl->initialized = false;
}

void PhScriptingServer::registerLanguage(
    const std::shared_ptr<PhScriptingLanguage> &backend) {
  if (!backend)
    return;

  const std::string &name = backend->getName();
  if (_impl->languageBackends.contains(name))
    return;

  _impl->languageBackends[name] = backend;
  PhProvided::note("scripting", name);
  refreshScriptAssetExtensions(_impl->languageBackends);
}

void PhScriptingServer::unregisterLanguage(const std::string &languageName) {
  // The domain and the types its modules defined belong to the language: left
  // behind, they would outlive the backend that can run them, and a later
  // registration of the same language would find a stale world already there.
  for (auto it = _impl->moduleLanguages.begin();
       it != _impl->moduleLanguages.end();) {
    if (it->second != languageName) {
      ++it;
      continue;
    }
    for (const std::string &className :
         PhScriptType::classesOfModule(it->first))
      PhScriptType::undefine(className);
    for (const std::string &enumName : PhScriptType::enumsOfModule(it->first))
      PhScriptType::undefineEnum(enumName);
    it = _impl->moduleLanguages.erase(it);
  }
  // A compiled language's enums belong to its assembly rather than to any one
  // file, so it files them under its own name; nothing above would find them.
  for (const std::string &enumName : PhScriptType::enumsOfModule(languageName))
    PhScriptType::undefineEnum(enumName);

  _impl->domains.erase(languageName);
  _impl->languageBackends.erase(languageName);
  refreshScriptAssetExtensions(_impl->languageBackends);
}

PhScriptResult PhScriptingServer::runString(const std::string &code,
                                            const std::string &languageName) {
  auto it = _impl->languageBackends.find(languageName);
  if (it == _impl->languageBackends.end())
    return PhScriptResult::fail("Scripting language not registered: " +
                                languageName);

  if (auto backend = it->second.lock()) {
    return backend->runString(code);
  }
  _impl->languageBackends.erase(it);
  return PhScriptResult::fail("Scripting language expired: " + languageName);
}

PhScriptResult
PhScriptingServer::runStringWithContext(const std::string &code,
                                        const std::string &languageName,
                                        const PhScriptContext &context) {
  auto it = _impl->languageBackends.find(languageName);
  if (it == _impl->languageBackends.end())
    return PhScriptResult::fail("Scripting language not registered: " +
                                languageName);

  if (auto backend = it->second.lock()) {
    return backend->runStringWithContext(code, context);
  }
  _impl->languageBackends.erase(it);
  return PhScriptResult::fail("Scripting language expired: " + languageName);
}

PhScriptCompletionResult
PhScriptingServer::complete(const std::string &code,
                            const std::string &languageName, int64_t cursor) {
  return completeWithContext(code, languageName, cursor, {});
}

PhScriptCompletionResult PhScriptingServer::completeWithContext(
    const std::string &code, const std::string &languageName, int64_t cursor,
    const PhScriptContext &context) {
  auto it = _impl->languageBackends.find(languageName);
  if (it == _impl->languageBackends.end())
    return PhScriptCompletionResult::fail(
        "Scripting language not registered: " + languageName);

  if (auto backend = it->second.lock()) {
    return backend->completeWithContext(code, cursor, context);
  }
  _impl->languageBackends.erase(it);
  return PhScriptCompletionResult::fail("Scripting language expired: " +
                                        languageName);
}

PhScriptResult PhScriptingServer::runFile(const std::string &path) {
  namespace fs = std::filesystem;

  const fs::path resolvedPath = PhFilePath::resolve(path);
  if (!fs::exists(resolvedPath))
    return PhScriptResult::fail("Script file not found: " + path);

  const std::string extension = PhFilePath::toUtf8(resolvedPath.extension());
  std::string languageName = _impl->getLanguageForExtension(extension);

  if (languageName.empty())
    return PhScriptResult::fail("No scripting language for extension: " +
                                extension);

  auto it = _impl->languageBackends.find(languageName);
  if (it == _impl->languageBackends.end())
    return PhScriptResult::fail("Scripting language not registered: " +
                                languageName);

  if (auto backend = it->second.lock()) {
    return backend->runFile(PhFilePath::toUtf8(resolvedPath));
  }
  _impl->languageBackends.erase(it);
  return PhScriptResult::fail("Scripting language expired: " + languageName);
}

std::shared_ptr<PhScriptDomain>
PhScriptingServer::domain(const std::string &languageName) {
  if (auto it = _impl->domains.find(languageName); it != _impl->domains.end())
    return it->second;

  auto backendIt = _impl->languageBackends.find(languageName);
  if (backendIt == _impl->languageBackends.end())
    return nullptr;
  auto backend = backendIt->second.lock();
  if (!backend || !backend->caps().classes)
    return nullptr;

  auto created = backend->createDomain();
  if (!created)
    return nullptr;

  // Imports between script assets resolve through the asset layer, which the
  // language knows nothing about.
  created->setModuleResolver([this, languageName](const std::string &name)
                                 -> std::optional<PhScriptModuleSource> {
    return resolveScriptModule(languageName, name);
  });
  created->setOrphanSweeper(
      [this, languageName] { forgetOrphanedModules(languageName); });

  _impl->domains.emplace(languageName, created);
  return created;
}

std::optional<PhScriptModuleSource>
PhScriptingServer::resolveScriptModule(const std::string &languageName,
                                       const std::string &importName) {
  if (importName.empty())
    return std::nullopt;
  auto &engine = PhEngine::getInstance();
  auto *assets = &engine.getSubsystem<PhAssetServer>();
  auto *resources = &engine.getSubsystem<PhResourceServer>();

  // "util.Shared" addresses assets/util/Shared.*, so an import path reads like
  // the folder tree the user already sees.
  std::string relative = importName;
  std::ranges::replace(relative, '.', '/');

  for (const auto &assetPath : assets->assetPathsOfType("ScriptResource")) {
    const PhAsset *asset = assets->getByPath(assetPath);
    if (!asset)
      continue;

    const std::filesystem::path path(assetPath);
    std::string stem = PhFilePath::toUtf8(path.stem());
    // The asset path carries the .asset suffix; the script's own name is what
    // an import spells.
    if (stem.ends_with(".asset"))
      stem.erase(stem.size() - 6);
    if (stem != relative && !assetPath.ends_with(relative + ".asset") &&
        !assetPath.ends_with(relative + ".py.asset"))
      continue;

    auto resource = std::dynamic_pointer_cast<PhScriptResource>(
        assets->openAsset(assetPath));
    if (!resource || resource->language() != languageName)
      continue;
    if (!resource->isLoaded())
      resource->load();

    PhScriptModuleSource source;
    source.id = "asset:" + resource->getId();
    source.code = resource->text();
    source.path = resource->sourcePath();
    return source;
  }
  return std::nullopt;
}

PhScriptModuleResult
PhScriptingServer::loadModule(const std::string &languageName,
                              const PhScriptModuleSource &source) {
  auto scriptDomain = domain(languageName);
  if (!scriptDomain)
    return PhScriptModuleResult::fail("No class-capable scripting language: " +
                                      languageName);

  // Which language owns this module and where it came from, recorded before
  // anything is judged. A module that did not compile is exactly the one about
  // to be edited, and without these two it is neither watched nor reloadable --
  // so the fix would never be noticed and the script would stay broken until
  // something else happened to reload it.
  const auto remember = [this, &languageName,
                         &source](const std::string &moduleId) {
    _impl->moduleLanguages[moduleId] = languageName;
    if (!source.path.empty()) {
      _impl->modulePaths[moduleId] = source.path;
      watchScriptFile(source.path);
    }
  };

  // A module id as a person would name it: the file it came from, when there is
  // one. "asset:76f935b1-6e1b-..." names nothing anybody can go and edit.
  const auto describeModule = [this, &source](const std::string &moduleId) {
    if (moduleId == source.id && !source.path.empty())
      return source.path;
    const auto it = _impl->modulePaths.find(moduleId);
    return it == _impl->modulePaths.end() ? moduleId : it->second;
  };

  PhScriptModuleResult result = scriptDomain->loadModule(source);
  reportCompile(languageName, source.id, describeModule(source.id), source.code,
                result);
  if (!result.success) {
    remember(source.id);
    return result;
  }

  // Classes that disappeared from the module go with it; the ones that remain
  // are redefined in place so live objects keep their type.
  const auto previous = PhScriptType::classesOfModule(result.moduleId);
  for (const std::string &name : previous) {
    const bool stillDefined =
        std::ranges::any_of(result.classes, [&name](const PhScriptClass &c) {
          return c.name == name;
        });
    if (!stillDefined)
      PhScriptType::undefine(name);
  }

  // Enums first: a member names one, and the panel asks the registry for the
  // choices by that name.
  for (const std::string &name : PhScriptType::enumsOfModule(result.moduleId)) {
    const bool stillDeclared =
        std::ranges::any_of(result.enums, [&name](const PhScriptEnum &e) {
          return e.name == name;
        });
    if (!stillDeclared)
      PhScriptType::undefineEnum(name);
  }
  std::set<std::string> refused;
  for (const PhScriptEnum &declared : result.enums) {
    if (PhScriptType::defineEnum(declared))
      continue;
    refused.insert(declared.name);
    // Said here rather than where it was refused, because naming a module to a
    // person is this layer's job: it is the one that knows a module id came
    // from a file.
    const std::string owner = PhScriptType::moduleOfEnum(declared.name);
    if (owner.empty())
      PH_LOG_ERROR("Script enum '{}' in {}: the engine already has a type of "
                   "that name. Rename it -- an enum is saved and looked up by "
                   "its name, so there can only be one.",
                   declared.name, describeModule(result.moduleId));
    else
      PH_LOG_ERROR("Script enum '{}' is declared in {} and again in {}. Only "
                   "the first is used. Rename one -- an enum is saved and "
                   "looked up by its name, so there can only be one.",
                   declared.name, describeModule(owner),
                   describeModule(result.moduleId));
  }

  for (PhScriptClass &cls : result.classes) {
    // A member whose enum was refused must not keep naming it: the panel looks
    // an enum up by name, and the name belongs to somebody else's now -- so the
    // row would quietly offer another script's choices. A plain number is the
    // honest answer, and the error above says why.
    for (PhScriptProperty &property : cls.properties) {
      const size_t removed =
          std::erase_if(property.metadata, [&refused](const auto &entry) {
            return entry.first == "enum" &&
                   refused.contains(entry.second.toString());
          });
      if (removed > 0)
        PH_LOG_WARN("Script class {}: '{}' shows a number rather than a list, "
                    "because the enum it names is another script's",
                    cls.name, property.name);
    }
    PhScriptType::define(cls);
  }

  // The build replaced the assembly, so every object of this language died
  // with the old one -- including ones in a scene that is running. Queueing
  // them puts the rebuild through the reload path, which is the only place that
  // knows how to touch an object on the thread that owns it.
  if (scriptDomain->takeInstancesInvalidated())
    for (const auto &[moduleId, owner] : _impl->moduleLanguages)
      if (owner == languageName)
        queueReload(moduleId);

  remember(result.moduleId);
  return result;
}

void PhScriptingServer::reportCompile(const std::string &languageName,
                                      const std::string &moduleId,
                                      const std::string &described,
                                      const std::string &code,
                                      const PhScriptModuleResult &result) {
  // Loading is not news. Every start-up loads every script, and the asset
  // browser loads one again whenever a folder is expanded -- saying so would
  // bury the log in lines nobody asked for. What the author wants to hear is
  // that the file they just edited was built again, and how it went.
  const size_t hash = std::hash<std::string>{}(code);
  const auto [source, firstLoad] =
      _impl->lastSourceHash.try_emplace(moduleId, hash);
  const bool recompiled = !firstLoad && source->second != hash;
  source->second = hash;

  // A language that builds compiles the whole project at once, so its failure
  // belongs to the project and not to whichever script happened to ask --
  // naming this one would point the author at a file that is very likely fine,
  // and every script in the project would repeat the same wall of text.
  const bool projectWide =
      !result.success && languageCaps(languageName).compile;
  // Keyed on the module that was *asked* for: a failure carries no module id,
  // so keying on the result's would file it separately and leave the recovery
  // looking like nothing had changed.
  const std::string key = projectWide ? "language:" + languageName : moduleId;
  std::string &previous = _impl->lastReportedOutcome[key];
  const bool wasBroken = !previous.empty() && previous.front() == '!';

  if (!result.success) {
    const std::string outcome = "!" + result.diagnostic;
    if (previous == outcome)
      return; // the same complaint, already made
    previous = outcome;
    // Itemised, each at its own line: a build with five errors is five
    // entries, each of which opens where it points.
    if (!result.diagnostics.empty()) {
      for (const PhScriptDiagnostic &item : result.diagnostics) {
        const std::string message =
            projectWide ? std::format("{}: {}", languageName, item.message)
                        : std::format("{} does not compile:\n{}", described,
                                      item.message);
        PhLog::logAt(item.warning ? PhLog::Level::Warn : PhLog::Level::Error,
                     item.file, item.line, message);
      }
    } else if (projectWide) {
      PH_LOG_ERROR("The project's {} scripts do not compile:\n{}", languageName,
                   result.diagnostic);
    } else {
      PH_LOG_ERROR("{} does not compile:\n{}", described, result.diagnostic);
    }
    return;
  }

  std::string classes;
  for (const PhScriptClass &declared : result.classes)
    classes += (classes.empty() ? "" : ", ") + declared.name;
  previous = classes;

  // Nothing was rebuilt, so there is nothing to report -- unless it was broken
  // until now, which is worth saying however it came to be fixed: a script can
  // be put right by an edit to another file, and reporting its recovery by
  // going quiet reads exactly like nothing having happened.
  if (!recompiled && !wasBroken)
    return;

  if (classes.empty())
    PH_LOG_INFO("Recompiled {}: no classes", described);
  else
    PH_LOG_INFO("Recompiled {}: {}", described, classes);
}

bool PhScriptingServer::unloadModule(const std::string &languageName,
                                     const std::string &moduleId) {
  auto scriptDomain = domain(languageName);
  if (!scriptDomain)
    return false;
  for (const std::string &name : PhScriptType::classesOfModule(moduleId))
    PhScriptType::undefine(name);
  for (const std::string &name : PhScriptType::enumsOfModule(moduleId))
    PhScriptType::undefineEnum(name);
  _impl->moduleLanguages.erase(moduleId);
  return scriptDomain->unloadModule(moduleId);
}

bool PhScriptingServer::forgetScriptAsset(const std::string &assetId) {
  const std::string moduleId = "asset:" + assetId;
  auto it = _impl->moduleLanguages.find(moduleId);
  if (it == _impl->moduleLanguages.end())
    return false;

  const std::string languageName = it->second;
  // Before the module goes, so the objects that referenced it are already let
  // go of by the time its classes are undefined.
  PhScriptHost::forgetAsset(assetId, "The script asset was deleted");
  _impl->modulePaths.erase(moduleId);
  _impl->lastDiagnostics.erase(moduleId);
  _impl->lastReportedOutcome.erase(moduleId);
  {
    std::lock_guard lock(_impl->reloadMutex);
    _impl->pendingReloads.erase(moduleId);
  }
  // A compiler builds the whole project at once, so the file has to leave the
  // build as well; the domain owns that, and unloadModule is how it is told.
  return unloadModule(languageName, moduleId);
}

size_t PhScriptingServer::forgetOrphanedModules(const std::string &languageName) {
  const auto domainIt = _impl->domains.find(languageName);
  if (domainIt == _impl->domains.end())
    return 0;
  const std::shared_ptr<PhScriptDomain> scriptDomain = domainIt->second;

  // An embedded module is named after its object (PhScriptSource::moduleId),
  // and is still wanted while that object exists and still keeps its script
  // inside -- one switched to an asset has let go of it too.
  //
  // Existing, not attached: a scene that is loaded but not playing has bound
  // no instance, and its scripts are still its own.
  std::unordered_set<std::string> owners;
  for (PhScriptHost *host : PhScriptHost::liveHosts()) {
    if (!host || host->scriptMode() != PhScriptSourceMode::Embedded)
      continue;
    if (PhObject *owner = host->scriptOwnerObject())
      owners.insert(owner->getId());
  }

  constexpr std::string_view kEmbedded = "embedded:";
  size_t forgotten = 0;
  for (const std::string &moduleId : scriptDomain->moduleIds()) {
    if (!moduleId.starts_with(kEmbedded) ||
        owners.contains(moduleId.substr(kEmbedded.size())))
      continue;
    _impl->modulePaths.erase(moduleId);
    _impl->lastDiagnostics.erase(moduleId);
    _impl->lastReportedOutcome.erase(moduleId);
    _impl->lastSourceHash.erase(moduleId);
    {
      std::lock_guard lock(_impl->reloadMutex);
      _impl->pendingReloads.erase(moduleId);
    }
    if (unloadModule(languageName, moduleId))
      ++forgotten;
  }
  if (forgotten > 0)
    PH_LOG_INFO("{}: left {} script(s) of deleted objects out of the build",
                languageName, forgotten);
  return forgotten;
}

std::vector<PhScriptClass> PhScriptingServer::classesOfScript(
    const std::shared_ptr<PhScriptResource> &script) {
  if (!script)
    return {};
  if (!script->isLoaded())
    script->load();
  if (script->language().empty() || script->text().empty())
    return {};

  PhScriptModuleSource source;
  source.id = "asset:" + script->getId();
  source.code = script->text();
  source.path = script->sourcePath();

  const PhScriptModuleResult result = loadModule(script->language(), source);
  if (result.success) {
    _impl->lastDiagnostics.erase(source.id);
    return result.classes;
  }

  // Kept so scriptDiagnostic() can answer "why was that list empty" for this
  // script: a script that does not compile has no classes, so every list it
  // should appear in is simply empty -- and silence there is indistinguishable
  // from "this script defines nothing", which is the difference between a typo
  // and a design decision. Saying it in the log is loadModule's job.
  _impl->lastDiagnostics[source.id] = result.diagnostic;
  return {};
}

size_t PhScriptingServer::discoverProjectScripts() {
  auto *assets = &PhEngine::getInstance().getSubsystem<PhAssetServer>();
  PhTypeInfo *scriptType = PhTypeRegistry::getTypeByName("ScriptResource");
  if (!scriptType)
    return 0;

  size_t described = 0;
  for (const PhAsset *asset : assets->allAssets()) {
    if (!asset || !asset->isValid())
      continue;
    PhTypeInfo *type = PhTypeRegistry::getTypeByName(asset->typeName);
    if (!type || (type != scriptType &&
                  !PhTypeRegistry::isDerivedFrom(type, scriptType)))
      continue;

    auto script = std::dynamic_pointer_cast<PhScriptResource>(
        assets->openAssetById(asset->id));
    if (!script)
      continue;
    if (!classesOfScript(script).empty())
      ++described;
  }
  return described;
}

PhScriptLanguageCaps
PhScriptingServer::languageCaps(const std::string &languageName) const {
  auto it = _impl->languageBackends.find(languageName);
  if (it == _impl->languageBackends.end())
    return {};
  auto backend = it->second.lock();
  return backend ? backend->caps() : PhScriptLanguageCaps{};
}

std::string PhScriptingServer::scriptDiagnostic(
    const std::shared_ptr<PhScriptResource> &script) {
  if (!script)
    return {};
  auto it = _impl->lastDiagnostics.find("asset:" + script->getId());
  return it == _impl->lastDiagnostics.end() ? std::string{} : it->second;
}

std::string PhScriptingServer::classFollowingAsset(
    const std::shared_ptr<PhScriptResource> &script,
    const std::string &assetBaseName) {
  if (!script)
    return {};
  const std::vector<PhScriptClass> classes = classesOfScript(script);
  if (classes.empty())
    return {};
  // One class is the asset's own, whatever the two happen to be called now.
  if (classes.size() == 1)
    return classes.front().name;

  const std::string wanted = PhScriptNaming::classIdentifier(assetBaseName);
  for (const PhScriptClass &declared : classes)
    if (declared.name == wanted)
      return declared.name;
  return {};
}

namespace {

// `text` with the class named `from` named `to`, but only where the file says
// the word is a type: `__type = "Spinner"` (or `"__type": "Spinner"`) and the
// `className` a script slot holds. Everything else it appears in -- an object
// named after its script, a label, a comment -- means something else.
//
// Reads either format because the archive writes TOML for scenes and JSON for
// graphs, and the two differ only in how a key is quoted and separated.
std::string phRenameTypeReferences(const std::string &text,
                                   const std::string &from,
                                   const std::string &to) {
  const std::string quoted = "\"" + from + "\"";
  const auto isKeyChar = [](unsigned char ch) {
    return std::isalnum(ch) != 0 || ch == '_';
  };

  std::string out;
  out.reserve(text.size());
  size_t at = 0;
  while (true) {
    const size_t found = text.find(quoted, at);
    if (found == std::string::npos) {
      out.append(text, at, std::string::npos);
      return out;
    }

    // Back over the separator to the key that introduced this value.
    size_t cursor = found;
    while (cursor > 0 &&
           std::isspace(static_cast<unsigned char>(text[cursor - 1])))
      --cursor;
    const bool assigned =
        cursor > 0 && (text[cursor - 1] == '=' || text[cursor - 1] == ':');
    if (assigned) {
      --cursor;
      while (cursor > 0 &&
             std::isspace(static_cast<unsigned char>(text[cursor - 1])))
        --cursor;
      if (cursor > 0 && text[cursor - 1] == '"')
        --cursor; // a JSON key is quoted
    }
    const size_t keyEnd = cursor;
    while (cursor > 0 &&
           isKeyChar(static_cast<unsigned char>(text[cursor - 1])))
      --cursor;
    const std::string key = text.substr(cursor, keyEnd - cursor);

    out.append(text, at, found - at);
    out.append(assigned && (key == "__type" || key == "className")
                   ? "\"" + to + "\""
                   : quoted);
    at = found + quoted.size();
  }
}

// The files a project keeps objects in. A script class can only be named as a
// type in one of these.
bool phHoldsObjects(const std::string &path) {
  for (const char *extension : {".scene", ".prefab", ".graph"})
    if (path.size() > std::strlen(extension) &&
        path.compare(path.size() - std::strlen(extension),
                     std::strlen(extension), extension) == 0)
      return true;
  return false;
}

} // namespace

size_t
PhScriptingServer::renameClassInProjectFiles(const std::string &oldClassName,
                                             const std::string &newClassName) {
  if (oldClassName.empty() || newClassName.empty() ||
      oldClassName == newClassName)
    return 0;
  auto *assets = &PhEngine::getInstance().getSubsystem<PhAssetServer>();

  size_t changed = 0;
  for (const PhAsset *asset : assets->allAssets()) {
    if (!asset)
      continue;
    const std::string path = PhAssetServer::resolveSource(*asset);
    if (path.empty() || !phHoldsObjects(path) || !PhFile::exists(path))
      continue;

    PhFile file(path);
    if (!file.open(PhFile::ReadOnly | PhFile::Text))
      continue;
    const std::string text = file.readAll();
    file.close();

    const std::string renamed =
        phRenameTypeReferences(text, oldClassName, newClassName);
    if (renamed == text)
      continue;

    if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text) ||
        !file.write(renamed)) {
      PH_LOG_WARN("Renaming {} to {}: {} could not be rewritten", oldClassName,
                  newClassName, path);
      continue;
    }
    file.close();
    ++changed;
  }
  return changed;
}

std::string PhScriptingServer::renameClassInCode(
    const std::string &languageName, const std::string &code,
    const std::string &from, const std::string &to) const {
  const auto backend = _impl->languageBackends.find(languageName);
  auto language = backend == _impl->languageBackends.end()
                      ? nullptr
                      : backend->second.lock();
  return language ? language->renameClass(code, from, to) : code;
}

size_t PhScriptingServer::renameScriptReferences(
    const std::string &exceptAssetId, const std::string &oldClassName,
    const std::string &newClassName, const std::string &oldImportName,
    const std::string &newImportName) {
  auto *assets = &PhEngine::getInstance().getSubsystem<PhAssetServer>();
  size_t changed = 0;
  for (const auto &assetPath : assets->assetPathsOfType("ScriptResource")) {
    const PhAsset *asset = assets->getByPath(assetPath);
    if (!asset || asset->id == exceptAssetId)
      continue;
    auto other = std::dynamic_pointer_cast<PhScriptResource>(
        assets->openAsset(assetPath));
    if (!other)
      continue;
    if (!other->isLoaded())
      other->load();

    const auto backend = _impl->languageBackends.find(other->language());
    auto language = backend == _impl->languageBackends.end()
                        ? nullptr
                        : backend->second.lock();
    if (!language)
      continue;

    const std::string before = other->text();
    std::string after =
        language->renameClass(before, oldClassName, newClassName);
    // The name a script is imported by is its asset's, which the rename moved.
    // Only when it is a word of its own: usually it is the class name again,
    // and replacing it twice would be replacing what was already replaced.
    if (!oldImportName.empty() && oldImportName != oldClassName)
      after = language->renameClass(after, oldImportName, newImportName);
    if (after == before)
      continue;

    other->setText(after);
    if (!other->saveSource()) {
      PH_LOG_WARN("Renaming {} to {}: {} could not be rewritten", oldClassName,
                  newClassName, assetPath);
      continue;
    }
    // Its classes are built from text that just changed.
    queueReload("asset:" + other->getId());
    ++changed;
  }
  return changed;
}

std::string PhScriptingServer::renameScriptClass(
    const std::shared_ptr<PhScriptResource> &script,
    const std::string &oldClassName, const std::string &newClassName,
    const std::string &oldImportName, const std::string &newImportName) {
  if (!script || oldClassName.empty() || newClassName.empty())
    return "No class to rename";
  if (oldClassName == newClassName)
    return {};

  const std::string moduleId = "asset:" + script->getId();
  if (const std::string conflict =
          PhScriptType::nameConflict(newClassName, moduleId);
      !conflict.empty())
    return conflict;

  const auto backend = _impl->languageBackends.find(script->language());
  auto language = backend == _impl->languageBackends.end()
                      ? nullptr
                      : backend->second.lock();
  if (!language)
    return "No backend for '" + script->language() + "'";

  const std::string renamed =
      language->renameClass(script->text(), oldClassName, newClassName);
  if (renamed == script->text())
    return "'" + oldClassName + "' was not found in the file";
  script->setText(renamed);
  if (!script->saveSource())
    return "The file could not be written";

  // The objects running it, taken before the reload: undefining the old class
  // is what leaves them holding nothing, and afterwards there is no name left
  // to find them by. Their state comes along for the same reason a hot reload
  // carries it -- the class was recompiled, the object was not.
  struct Bound {
    PhScriptHost *host = nullptr;
    bool wasLive = false;
    std::vector<PhScriptInstance::StateEntry> state;
  };
  std::vector<Bound> running;
  for (PhScriptHost *host : PhScriptHost::liveHosts()) {
    if (!host || host->scriptClassName() != oldClassName)
      continue;
    Bound bound{host, false, {}};
    if (PhScriptInstance *instance = host->scriptInstance()) {
      bound.wasLive = true;
      bound.state = instance->captureState();
    }
    running.push_back(std::move(bound));
  }

  PhScriptModuleSource source;
  source.id = moduleId;
  source.code = renamed;
  source.path = script->sourcePath();
  const PhScriptModuleResult result = loadModule(script->language(), source);
  if (!result.success)
    return result.diagnostic;

  // Pointed at the new name rather than left missing: the class did not go
  // away, it is called something else, and an object that says otherwise turns
  // an open scene into a screenful of broken scripts.
  for (Bound &bound : running) {
    PhScriptSource pointed = bound.host->scriptSource();
    pointed.className = newClassName;
    bound.host->setScriptSource(std::move(pointed));
    // Running before, running after: an object that was executing must not be
    // quietly stopped by a rename. One that was only bound stays only bound --
    // a rename is not what starts a script.
    if (!bound.wasLive) {
      bound.host->resolveScriptClass();
      continue;
    }
    if (!bound.host->attachScript())
      continue;
    if (PhScriptInstance *instance = bound.host->scriptInstance();
        instance && !bound.state.empty())
      instance->restoreState(bound.state);
  }

  // And the scenes nobody has open, which hold the name and nothing else.
  if (const size_t files =
          renameClassInProjectFiles(oldClassName, newClassName);
      files > 0)
    PH_LOG_INFO("Renamed script class {} to {} in {} project file(s)",
                oldClassName, newClassName, files);

  // And the other scripts that name it. Left behind, they fail on the next
  // load -- a Python import that resolves to nothing, a C# type that no longer
  // exists -- with nothing to say the rename was what did it.
  if (const size_t scripts =
          renameScriptReferences(script->getId(), oldClassName, newClassName,
                                 oldImportName, newImportName);
      scripts > 0)
    PH_LOG_INFO("Renamed script class {} to {} in {} other script(s)",
                oldClassName, newClassName, scripts);
  return {};
}

void PhScriptingServer::watchScriptFile(const std::string &path) {
  if (!path.empty())
    _impl->watcher.watch(path);
}

void PhScriptingServer::queueReload(const std::string &moduleId) {
  if (moduleId.empty())
    return;
  std::lock_guard lock(_impl->reloadMutex);
  _impl->pendingReloads.insert(moduleId);
}

void PhScriptingServer::pollWatchedFiles() {
  for (const PhFileEvent &event : _impl->watcher.poll()) {
    if (event.change == PhFileChange::Removed)
      continue; // a save that replaces the file reports Created right after
    for (const auto &[moduleId, path] : _impl->modulePaths)
      if (path == event.path)
        queueReload(moduleId);
  }
}

std::vector<std::string> PhScriptingServer::reloadQueuedModules(bool wait) {
  std::unordered_set<std::string> queued;
  {
    std::lock_guard lock(_impl->reloadMutex);
    queued.swap(_impl->pendingReloads);
  }

  // Read every queued module first and hand the text to its domain, because a
  // compiled language has to have the new source staged before its build
  // starts. Nothing is compiled yet at this point.
  std::vector<PhScriptModuleSource> sources;
  sources.reserve(queued.size());
  for (const std::string &moduleId : queued) {
    auto languageIt = _impl->moduleLanguages.find(moduleId);
    auto pathIt = _impl->modulePaths.find(moduleId);
    if (languageIt == _impl->moduleLanguages.end() ||
        pathIt == _impl->modulePaths.end())
      continue;

    // An asset-backed module has a resource in front of it holding the text.
    // Refreshing that first matters: attaching a host re-reads the resource,
    // so a stale copy there would undo the reload the moment anything
    // re-attached.
    std::shared_ptr<PhScriptResource> script;
    if (moduleId.starts_with("asset:")) {
      script = std::dynamic_pointer_cast<PhScriptResource>(
          PhEngine::getInstance().getSubsystem<PhResourceServer>().getById(
              moduleId.substr(6)));
      if (script)
        script->reload();
    }

    PhScriptModuleSource source;
    source.id = moduleId;
    source.path = pathIt->second;
    if (script) {
      source.code = script->text();
    } else {
      PhFile file(pathIt->second);
      if (!file.open(PhFile::ReadOnly | PhFile::Text))
        continue;
      source.code = file.readAll();
    }

    if (auto domain = this->domain(languageIt->second))
      domain->stageModule(source);
    sources.push_back(std::move(source));
  }

  // A language that needs a build gets one now, off this thread. Until it
  // finishes the modules stay queued, so a save costs the editor nothing and
  // the change lands on the frame the compiler is done.
  std::unordered_set<std::string> deferred;
  for (const PhScriptModuleSource &source : sources) {
    auto domain = this->domain(_impl->moduleLanguages[source.id]);
    if (domain && !domain->prepareBuild(wait))
      deferred.insert(source.id);
  }
  if (!deferred.empty()) {
    std::lock_guard lock(_impl->reloadMutex);
    _impl->pendingReloads.insert(deferred.begin(), deferred.end());
  }

  std::unordered_set<std::string> changed;
  for (const PhScriptModuleSource &source : sources) {
    if (deferred.contains(source.id))
      continue;

    // The classes this module owned before recompiling: their objects have to
    // be rebuilt too, even for a class the new source dropped.
    const auto previous = PhScriptType::classesOfModule(source.id);

    const PhScriptModuleResult result =
        loadModule(_impl->moduleLanguages[source.id], source);
    if (!result.success)
      continue; // loadModule said what went wrong

    changed.insert(previous.begin(), previous.end());
    for (const PhScriptClass &cls : result.classes)
      changed.insert(cls.name);
    ++_impl->reloadedModuleCount;
  }

  return {changed.begin(), changed.end()};
}

size_t PhScriptingServer::rebuildHosts(
    const std::vector<std::string> &classNames,
    const std::function<bool(PhScriptHost *)> &accept) {
  if (classNames.empty())
    return 0;
  const std::unordered_set<std::string> names(classNames.begin(),
                                              classNames.end());

  size_t rebuilt = 0;
  for (PhScriptHost *host : PhScriptHost::liveHosts()) {
    if (!host)
      continue;
    // A host with no class is always worth another try: it is the one that
    // could not resolve last time, and a reload is exactly the event that might
    // have fixed it. Matching by class name cannot find it -- that is what it
    // does not have.
    if (!host->scriptMissing() && !names.contains(host->scriptClassName()))
      continue;
    if (accept && !accept(host))
      continue;
    if (host->reattachScript())
      ++rebuilt;
  }
  return rebuilt;
}

size_t PhScriptingServer::processReloads() {
  _impl->reloadedModuleCount = 0;
  // A single-threaded caller has nothing to do while a compiler runs, so it
  // waits rather than being handed an empty result to poll on.
  const std::vector<std::string> changed = reloadQueuedModules(true);
  rebuildHosts(changed, {});
  return _impl->reloadedModuleCount;
}

PhScriptAttachResult
PhScriptingServer::resolveClass(const PhScriptSource &source,
                                const std::string &ownerId) {
  PhScriptAttachResult result;

  const std::string languageName = source.sourceLanguage();
  if (languageName.empty()) {
    result.diagnostic = "No scripting language set";
    return result;
  }

  const std::string moduleId = source.moduleId(ownerId);
  if (moduleId.empty()) {
    result.diagnostic = "Script source has no module";
    return result;
  }

  PhScriptModuleSource moduleSource;
  moduleSource.id = moduleId;
  moduleSource.code = source.sourceCode();
  // An asset-backed script has a file behind it: passing the path is what puts
  // it under the file watcher, so editing it outside the editor reloads.
  if (source.mode == PhScriptSourceMode::Asset)
    if (const auto *asset = source.asset.get())
      moduleSource.path = asset->sourcePath();

  const PhScriptModuleResult loaded = loadModule(languageName, moduleSource);
  if (!loaded.success) {
    result.diagnostic = loaded.diagnostic;
    return result;
  }

  // An unnamed class is unambiguous only when the module defines exactly one.
  std::string className = source.className;
  if (className.empty()) {
    if (loaded.classes.size() == 1) {
      className = loaded.classes.front().name;
    } else {
      result.diagnostic =
          loaded.classes.empty()
              ? "Script defines no class"
              : "Script defines several classes; name the one to use";
      return result;
    }
  }

  result.className = className;
  result.type = PhTypeRegistry::getTypeByName(className);
  if (!result.type)
    result.diagnostic = "Script class is not a registered type: " + className;
  return result;
}

PhScriptAttachResult PhScriptingServer::attach(const PhScriptSource &source,
                                               PhObject *host) {
  PhScriptAttachResult result;
  if (!host) {
    result.diagnostic = "No host object";
    return result;
  }

  // The class first, which costs no execution; only then is the script run.
  result = resolveClass(source, host->getId());
  if (!result.type)
    return result;

  auto scriptDomain = domain(source.sourceLanguage());
  if (!scriptDomain) {
    result.diagnostic = "No class-capable scripting language";
    return result;
  }

  result.instance = scriptDomain->instantiate(result.className, host);
  if (!result.instance)
    result.diagnostic =
        "Could not instantiate script class: " + result.className;
  return result;
}

std::string
PhScriptingServer::getSourceTemplate(const std::string &languageName,
                                     const std::string &className,
                                     const std::string &baseTypeName) const {
  auto it = _impl->languageBackends.find(languageName);
  if (it == _impl->languageBackends.end())
    return {};
  auto backend = it->second.lock();
  if (!backend)
    return {};

  // A caller with no opinion gets a 3D component, because that is what "a
  // script" means to most people opening a fresh project. Stated once, here,
  // rather than repeated as a default argument in every language backend.
  std::string base = baseTypeName;
  if (base.empty()) {
    const std::vector<std::string> allowed = PhScriptType::allowedBaseTypes();
    base = std::ranges::find(allowed, "Component3d") != allowed.end()
               ? "Component3d"
               : (allowed.empty() ? std::string{} : allowed.front());
  }
  return backend->getSourceTemplate(className, base);
}

bool PhScriptingServer::hasLanguage(const std::string &languageName) const {
  auto it = _impl->languageBackends.find(languageName);
  return it != _impl->languageBackends.end() && !it->second.expired();
}

std::string
PhScriptingServer::getLanguageForExtension(const std::string &extension) const {
  return _impl->getLanguageForExtension(extension);
}

std::string
PhScriptingServer::getLanguageForPath(const std::string &path) const {
  const std::filesystem::path scriptPath(path);
  return getLanguageForExtension(PhFilePath::toUtf8(scriptPath.extension()));
}

std::vector<std::string> PhScriptingServer::getRegisteredLanguages() const {
  std::vector<std::string> languages;
  for (const PhScriptLanguageInfo &info : getRegisteredLanguageInfos())
    languages.push_back(info.name);
  return languages;
}

std::vector<PhScriptLanguageInfo>
PhScriptingServer::getRegisteredLanguageInfos() const {
  return _impl->getRegisteredLanguageInfos();
}

std::string PhScriptingServer::Impl::getLanguageForExtension(
    const std::string &extension) const {
  // Registered backends are the only source of truth: a language the engine
  // cannot run has no business claiming an extension.
  const std::string normalizedExtension = normalizeExtension(extension);
  for (const auto &[name, backend] : languageBackends) {
    auto locked = backend.lock();
    if (!locked)
      continue;
    for (const std::string &claimed : locked->getExtensions())
      if (normalizeExtension(claimed) == normalizedExtension)
        return name;
  }
  return {};
}

std::vector<PhScriptLanguageInfo>
PhScriptingServer::Impl::getRegisteredLanguageInfos() const {
  std::vector<PhScriptLanguageInfo> languages;
  languages.reserve(languageBackends.size());
  for (const auto &[name, backend] : languageBackends) {
    if (auto locked = backend.lock())
      languages.push_back(
          {name, locked->getExtension(), locked->getDisplayName()});
  }
  std::sort(languages.begin(), languages.end(),
            [](const PhScriptLanguageInfo &a, const PhScriptLanguageInfo &b) {
              return a.name < b.name;
            });
  return languages;
}

PH_REGISTRATION {
  PhType<PhScriptingServer>("ScriptingServer")
      .module("Scripting")
      .constructor<>()
      .base_class<PhSubsystem>()
      .method("initialize", &PhScriptingServer::initialize)
      .method("finalize", &PhScriptingServer::finalize)
      .method("registerLanguage", &PhScriptingServer::registerLanguage)
      .params({"backend"})
      .meta(PhMeta::Internal, true)
      .method("unregisterLanguage", &PhScriptingServer::unregisterLanguage)
      .params({"languageName"})
      .meta(PhMeta::Internal, true)
      .method("runString", &PhScriptingServer::runString)
      .params({"code", "languageName"})
      .meta(PhMeta::Description,
            "Run code. It reaches anything reflected, e.g. "
            "PhEngine().get_subsystem(\"SceneServer\").get_scene(id); calls "
            "on a scene and its objects run on that scene's own thread. The "
            "last expression, or a variable named result, comes back as "
            "value, and print() as output. Edits made this way are not undo "
            "steps: use command_execute for a change the user may want to "
            "take back.")
      .method("runStringWithContext", &PhScriptingServer::runStringWithContext)
      .params({"code", "languageName", "context"})
      .method("runFile", &PhScriptingServer::runFile)
      .params({"path"})
      .method("complete", &PhScriptingServer::complete)
      .params({"code", "languageName", "cursor"})
      .defaults({-1})
      .method("completeWithContext", &PhScriptingServer::completeWithContext)
      .params({"code", "languageName", "cursor", "context"})
      .method("hasLanguage", &PhScriptingServer::hasLanguage)
      .params({"languageName"})
      .method("getLanguageForExtension",
              &PhScriptingServer::getLanguageForExtension)
      .params({"extension"})
      .method("getLanguageForPath", &PhScriptingServer::getLanguageForPath)
      .params({"path"})
      .method("getRegisteredLanguages",
              &PhScriptingServer::getRegisteredLanguages)
      .method("getRegisteredLanguageInfos",
              &PhScriptingServer::getRegisteredLanguageInfos);
}
