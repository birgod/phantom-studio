#include "PhRustDomain.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginServer.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariant.hpp>
#include <scripting/PhScriptStubGenerator.hpp>
#include <serialization/PhArchive.hpp>
#include "PhRustInstance.hpp"
#include "PhRustInterop.hpp"

#include <chrono>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>

namespace fs = std::filesystem;

namespace {

const std::string kLanguageName = "rust";

size_t loadedPlugins() {
  const auto *plugins = PhEngine::instance().findSubsystem<PhPluginServer>();
  return plugins ? plugins->loadedPluginCount() : 0;
}

// One spelling of a path, so the same file is one key however it was written.
// Engine paths arrive shortened ("assets://Spinner.rs") because that is what a
// resource stores, while the compiler reports absolute ones.
std::string canonicalFile(const std::string &path) {
  std::error_code ec;
  const fs::path resolved = fs::weakly_canonical(PhFilePath::resolve(path), ec);
  return (ec ? PhFilePath::resolve(path) : resolved).generic_string();
}

// The engine's name for a script member type, as the library reports it.
// Unresolvable ones are left null and the member is skipped rather than guessed
// at, which is what PhScriptProperty asks for.
PhTypeInfo *resolveMemberType(const std::string &name) {
  if (name.empty())
    return nullptr;
  if (name == "bool")
    return PhTypeRegistry::getType<bool>();
  if (name == "int")
    return PhTypeRegistry::getType<int64_t>();
  if (name == "double")
    return PhTypeRegistry::getType<double>();
  if (name == "string")
    return PhTypeRegistry::getType<std::string>();
  // Every list is the same type: the engine has no vector<T> to instantiate
  // from a name it learns at runtime, so a list is an ordered run of variants
  // and what it holds travels beside it, as the member's elementType.
  if (name == "list")
    return PhTypeRegistry::getType<std::vector<PhVariant>>();
  // Keyed by text for the same reason a list is type-erased: what the keys are
  // is a property of the script, not of the engine's container.
  if (name == "dict")
    return PhTypeRegistry::getType<std::map<std::string, PhVariant>>();
  return PhTypeRegistry::findType(name);
}

PhVariant defaultValueOf(const PhArchive &value, PhTypeInfo *type) {
  if (type == PhTypeRegistry::getType<bool>())
    return PhVariant(value.isBool() ? value.asBool() : false);
  if (type == PhTypeRegistry::getType<int64_t>())
    return PhVariant(value.isNumber() ? value.asInt() : int64_t{0});
  if (type == PhTypeRegistry::getType<double>())
    return PhVariant(value.isNumber() ? value.asDouble() : 0.0);
  if (type == PhTypeRegistry::getType<std::string>())
    return PhVariant(value.asString());
  return {};
}

// Editor hints, in whatever shape the attribute wrote them. Not checked against
// a list of known keys: native properties are not either.
std::vector<std::pair<std::string, PhVariant>>
metadataOf(const PhArchive &meta) {
  std::vector<std::pair<std::string, PhVariant>> entries;
  for (const auto &[key, value] : meta.members()) {
    if (value.isBool())
      entries.emplace_back(key, PhVariant(value.asBool()));
    else if (value.isInt())
      entries.emplace_back(key, PhVariant(value.asInt()));
    else if (value.isDouble())
      entries.emplace_back(key, PhVariant(value.asDouble()));
    else if (value.isString())
      entries.emplace_back(key, PhVariant(value.asString()));
  }
  return entries;
}

} // namespace

PhRustDomain::PhRustDomain(std::string cargo, std::string projectRoot,
                           std::string crateDir)
    : _projectRoot(std::move(projectRoot)), _crateDir(std::move(crateDir)),
      _project(std::move(cargo), _projectRoot,
               PhRustProject::buildRootOf(_projectRoot), _crateDir) {}

const std::string &PhRustDomain::languageName() const { return kLanguageName; }

void PhRustDomain::stageModule(const PhScriptModuleSource &source) {
  if (source.id.empty())
    return;

  // Only text that actually changed makes a build necessary. Without this,
  // merely looking at a script -- the property panel asking what classes it
  // declares -- would cost a full compile.
  const size_t hash = std::hash<std::string>{}(source.code);
  const auto [it, isNew] = _sourceHashes.try_emplace(source.id, hash);
  if (!isNew && it->second == hash)
    return;
  it->second = hash;
  _dirty = true;

  // A script kept inside its asset has no file of its own, so it is written
  // where the compiler can see it. One already in the asset tree compiles where
  // it lies: the file the author edits should be the file that builds.
  if (source.path.empty()) {
    _project.stageSource(source.id, source.code);
    _moduleForFile[canonicalFile(_project.stagedPathFor(source.id))] =
        source.id;
    _project.setModuleFile(source.id, _project.stagedPathFor(source.id));
  } else {
    _moduleForFile[canonicalFile(source.path)] = source.id;
    _project.setModuleFile(source.id, source.path);
  }

  // Remember the module even if it declares nothing: it may exist only to be
  // referenced by another.
  _modules.try_emplace(source.id);
  _stagingModuleId = source.id;
}

std::string PhRustDomain::stagedLibraryPath() {
  const fs::path directory =
      fs::path(_projectRoot) / ".phantom" / "rust" / "live";
  std::error_code ec;
  fs::create_directories(directory, ec);
  ++_generation;
  const fs::path built(_project.libraryPath());
  return (directory / std::format("{}.{}{}", built.stem().string(), _generation,
                                  built.extension().string()))
      .string();
}

bool PhRustDomain::prepareBuild(bool wait) {
  // A fetch changed what the scripts depend on: the same sources build into
  // something else now.
  if (!_building.valid()) {
    std::string fetched = _project.fetchedText();
    if (fetched != _fetchedSeen) {
      _fetchedSeen = std::move(fetched);
      _dirty = true;
    }
  }
  // So does a plugin: a script that did not compile for want of its types does.
  const size_t plugins = loadedPlugins();
  if (!_building.valid() && _apiPlugins && *_apiPlugins != plugins)
    _dirty = true;
  if (!_dirty && !_building.valid())
    return true;

  if (!_building.valid()) {
    // The engine API this project compiles against, written on the calling
    // thread before the compiler starts, and at the one moment it is known to
    // be needed: a plugin loaded a second ago has to be in it.
    if (_apiPlugins != plugins) {
      _apiPlugins = plugins;
      if (!PhScriptStubGenerator::writeRust(
              _projectRoot, (fs::path(_crateDir) / "phantom").generic_string()))
        PH_LOG_WARN("Rust: could not write the generated engine API under {}",
                    PhScriptStubGenerator::rustApiPath(_projectRoot));
    }

    // Nothing to compile: the library on disk was built from exactly these
    // files and none of them has changed. Building anyway spends cargo's own
    // startup on every launch of the editor to arrive at the file that is
    // already there.
    //
    // Where nothing can build, the library that came with the project is the
    // answer if it was built from these scripts.
    const bool upToDate = _project.isUpToDate();
    const bool prebuilt =
        !upToDate && !_project.canBuild() && _project.prebuiltMatches();
    if (upToDate || prebuilt) {
      _dirty = false;
      if (prebuilt)
        PH_LOG_INFO("Rust: no cargo here; the scripts run as the project's "
                    "build has them");
      std::string diagnostic;
      if (!describe(prebuilt ? _project.prebuiltLibraryPath()
                             : _project.libraryPath(),
                    diagnostic))
        _lastDiagnostic = diagnostic;
      _lastDiagnostics.clear();
      return true;
    }

    // Cleared before the compiler starts, not after: an edit arriving mid-build
    // must leave it set so the next call builds again rather than trusting a
    // library that predates the edit.
    _dirty = false;
    _building =
        std::async(std::launch::async, [this] { return _project.build(); });
  }

  if (!wait &&
      _building.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    return false;

  const PhRustProject::BuildResult built = _building.get();
  _building = {};

  if (!built.success) {
    // Finished, just not well. The previous definitions stay exactly as they
    // were: a typo must not take a running scene down with it.
    _lastDiagnostic = built.diagnostic;
    _lastDiagnostics = built.diagnostics;
    return true;
  }

  // Warnings are the author's to see even when the build worked -- one entry
  // each, at the line it is about.
  if (!built.diagnostics.empty()) {
    for (const PhScriptDiagnostic &item : built.diagnostics)
      PhLog::logAt(PhLog::Level::Warn, item.file, item.line,
                   "Rust: " + item.message);
  } else if (!built.diagnostic.empty()) {
    PH_LOG_WARN("Rust scripts built with warnings:\n{}", built.diagnostic);
  }

  std::string diagnostic;
  _lastDiagnostics.clear();
  if (!describe(built.libraryPath, diagnostic))
    _lastDiagnostic = diagnostic;
  return true;
}

PhScriptModuleResult
PhRustDomain::loadModule(const PhScriptModuleSource &source) {
  if (source.id.empty())
    return PhScriptModuleResult::fail("A module needs an id");

  stageModule(source);
  // Whoever calls this directly -- dropping a script on a node, opening one --
  // asked for the answer now, so a build it needs is waited for. The polling
  // path has already had prepareBuild() return true by the time it gets here.
  prepareBuild(true);

  if (!_lastDiagnostic.empty()) {
    PhScriptModuleResult failed = PhScriptModuleResult::fail(_lastDiagnostic);
    failed.diagnostics = _lastDiagnostics;
    return failed;
  }

  PhScriptModuleResult result =
      PhScriptModuleResult::ok(source.id, classesOf(source.id));
  result.enums = _enums;
  return result;
}

bool PhRustDomain::unloadModule(const std::string &moduleId) {
  auto it = _modules.find(moduleId);
  if (it == _modules.end())
    return false;

  _modules.erase(it);
  _sourceHashes.erase(moduleId);
  std::erase_if(_moduleForFile, [&moduleId](const auto &entry) {
    return entry.second == moduleId;
  });
  std::erase_if(_moduleForClass, [&moduleId](const auto &entry) {
    return entry.second == moduleId;
  });
  _project.forgetModule(moduleId);

  // The remaining scripts still have to compile without it -- in the next
  // build, not one of its own: the orphan sweep calls this from inside
  // prepareBuild(), and nothing needs the library without it sooner. Unloaded
  // through the server, its classes are undefined already, so what the old
  // library still holds of it is unreachable.
  _dirty = true;
  return true;
}

std::vector<std::string> PhRustDomain::moduleIds() const {
  std::vector<std::string> ids;
  ids.reserve(_modules.size());
  for (const auto &[id, classes] : _modules)
    ids.push_back(id);
  return ids;
}

std::vector<PhScriptClass>
PhRustDomain::classesOf(const std::string &moduleId) const {
  auto it = _modules.find(moduleId);
  return it == _modules.end() ? std::vector<PhScriptClass>() : it->second;
}

std::unique_ptr<PhScriptInstance>
PhRustDomain::instantiate(const std::string &className, PhObject *host) {
  if (!_library) {
    PH_LOG_WARN("Rust: no compiled scripts to build '{}' from", className);
    return nullptr;
  }

  const PhScriptClass *description = nullptr;
  for (const auto &[moduleId, classes] : _modules) {
    for (const PhScriptClass &candidate : classes) {
      if (candidate.name == className) {
        description = &candidate;
        break;
      }
    }
    if (description)
      break;
  }
  if (!description) {
    PH_LOG_WARN("Rust: no script class named '{}'", className);
    return nullptr;
  }

  // Lent for the call: the script object keeps a handle of its own to its host,
  // not the pointer, so it reaches the host only while the host is there
  // (PhScriptHandle) -- also from a job that outlives the instance.
  void *watched = phRustWatch(host);
  const uint64_t handle = _library->api().create(className.c_str(), watched);
  phRustReleaseWatch(watched);
  if (!handle) {
    PH_LOG_WARN("Rust: could not construct '{}'", className);
    return nullptr;
  }
  return std::make_unique<PhRustInstance>(_library, handle, *description);
}

bool PhRustDomain::describe(const std::string &libraryPath,
                            std::string &diagnostic) {
  // A copy under a name nothing has loaded, so this generation is genuinely
  // new code and not the mapping the loader already had.
  const std::string live = stagedLibraryPath();
  std::error_code ec;
  fs::copy_file(libraryPath, live, fs::copy_options::overwrite_existing, ec);
  if (ec) {
    diagnostic =
        std::format("Could not stage {}: {}", libraryPath, ec.message());
    return false;
  }

  std::shared_ptr<PhRustLibrary> library =
      PhRustLibrary::load(live, diagnostic);
  if (!library)
    return false;

  library->api().installHost(phRustHostApi());

  char *described = library->api().describe();
  const std::string json = described ? described : "";
  library->api().freeString(described);

  bool ok = false;
  const PhArchive parsed = PhArchive::fromJson(json, &ok);
  if (!ok) {
    diagnostic = "The script library could not be described";
    return false;
  }
  if (const PhArchive *error = parsed.find("error")) {
    diagnostic = error->isString() ? error->asString() : error->toJson();
    return false;
  }

  // Taking the new library is what invalidates everything built from the old
  // one. Set here rather than at load, so a library that failed to describe
  // leaves the running scene alone.
  _library = std::move(library);
  _instancesInvalidated = true;

  // Every module is re-described at once, because one crate is what the
  // compiler produced. Clearing first means a class deleted from a file
  // disappears here too.
  for (auto &[moduleId, classes] : _modules)
    classes.clear();

  // The enums belong to the crate rather than to any one file, so they are
  // filed under the language and reported whole with every module -- which is
  // what lets the server retract one that a script no longer declares.
  _enums.clear();
  for (const auto &entry : parsed["enums"].elements()) {
    PhScriptEnum declared;
    declared.name = entry.value("name", "");
    declared.moduleId = kLanguageName;
    for (const auto &value : entry["values"].elements())
      declared.values.emplace_back(value.value("name", ""),
                                   value.value("value", int64_t{0}));
    if (declared.isValid())
      _enums.push_back(std::move(declared));
  }

  for (const auto &entry : parsed["classes"].elements()) {
    PhScriptClass declared;
    declared.name = entry.value("name", "");
    declared.baseTypeName = entry.value("baseTypeName", "");
    declared.moduleId = moduleIdForSource(entry.value("sourceFile", ""));
    // The macro writes the file it expanded in, so a class always has one --
    // unlike C#, where a class with no executable code has no debug
    // information and no location. The fallbacks are kept anyway for a class
    // whose file is not under the asset tree.
    if (declared.moduleId.empty()) {
      const auto known = _moduleForClass.find(declared.name);
      declared.moduleId =
          known != _moduleForClass.end() ? known->second : _stagingModuleId;
    }
    if (!declared.isValid() || declared.moduleId.empty())
      continue;
    _moduleForClass[declared.name] = declared.moduleId;

    for (const auto &member : entry["properties"].elements()) {
      PhScriptProperty property;
      property.name = member.value("name", "");
      property.type = resolveMemberType(member.value("type", ""));
      if (property.name.empty() || !property.type)
        continue;
      property.defaultValue = defaultValueOf(member["default"], property.type);
      property.metadata = metadataOf(member["meta"]);
      declared.properties.push_back(std::move(property));
    }
    for (const auto &member : entry["methods"].elements()) {
      PhScriptMethod method;
      method.name = member.value("name", "");
      method.parameterCount = member.value("parameterCount", 0);
      if (!method.name.empty())
        declared.methods.push_back(std::move(method));
    }
    // Pins. Unlike a property, one whose type nothing here names still counts:
    // it connects as "any", and dropping it would lose the wire the graph was
    // drawn with.
    for (const auto &member : entry["ports"].elements()) {
      PhScriptPort port;
      port.name = member.value("name", "");
      if (port.name.empty())
        continue;
      port.output = member.value("output", false);
      port.exec = member.value("exec", false);
      port.dataType = member.value("dataType", "");
      if (!port.exec) {
        port.type = resolveMemberType(member.value("type", ""));
        if (port.type)
          port.defaultValue = defaultValueOf(member["default"], port.type);
      }
      declared.ports.push_back(std::move(port));
    }

    _modules[declared.moduleId].push_back(std::move(declared));
  }

  _lastDiagnostic.clear();
  diagnostic.clear();
  return true;
}

bool PhRustDomain::takeInstancesInvalidated() {
  const bool invalidated = _instancesInvalidated;
  _instancesInvalidated = false;
  return invalidated;
}

std::string
PhRustDomain::moduleIdForSource(const std::string &sourceFile) const {
  if (sourceFile.empty())
    return {};

  // The id the file was loaded under, when it was loaded at all.
  const auto known = _moduleForFile.find(canonicalFile(sourceFile));
  if (known != _moduleForFile.end())
    return known->second;

  // Otherwise it is a .rs the asset tree holds that nobody has asked about --
  // the whole tree compiles together, so its classes exist and are worth
  // keeping. Its place in the tree names it until something claims it.
  std::error_code ec;
  const fs::path relative = fs::relative(fs::path(canonicalFile(sourceFile)),
                                         fs::path(_projectRoot) / "assets", ec);
  if (ec || relative.empty() || *relative.begin() == "..")
    return {};
  fs::path id = relative;
  id.replace_extension();
  return id.generic_string();
}

// A binding kept alive for the life of the process, on purpose.
//
// The api's create() is a plain function pointer, so the class name has to
// travel as context -- and the chain holding that api may outlive the domain
// that made it, since a chain is only ever replaced, never edited. Leaking one
// small record per audio class is the same bargain the library itself makes,
// and for the same reason: what is still running must not be pulled out from
// under.
namespace {

struct RustAudioBinding {
  std::shared_ptr<PhRustLibrary> library;
  std::string className;
};

RustAudioBinding *makeBinding(std::shared_ptr<PhRustLibrary> library,
                              std::string className) {
  static std::vector<std::unique_ptr<RustAudioBinding>> bindings;
  static std::mutex mutex;
  std::lock_guard lock(mutex);
  for (const auto &existing : bindings)
    if (existing->library == library && existing->className == className)
      return existing.get();
  bindings.push_back(std::make_unique<RustAudioBinding>(
      RustAudioBinding{std::move(library), std::move(className)}));
  return bindings.back().get();
}

void *audioCreateThunk(void *context, int sampleRate, int blockSize,
                       int inputChannels, int outputChannels) {
  auto *binding = static_cast<RustAudioBinding *>(context);
  if (!binding || !binding->library->api().audioCreate)
    return nullptr;
  return binding->library->api().audioCreate(binding->className.c_str(),
                                             sampleRate, blockSize,
                                             inputChannels, outputChannels);
}

} // namespace

PhAudioNativeProcessorApi
PhRustDomain::audioProcessorApi(const std::string &className) {
  if (!_library || !_library->api().audioIsProcessor)
    return {};
  const PhRustScriptApi &api = _library->api();
  if (!api.audioIsProcessor(className.c_str()))
    return {};

  PhAudioNativeProcessorApi out;
  out.context = makeBinding(_library, className);
  out.create = &audioCreateThunk;
  out.destroy = api.audioDestroy;
  out.process = api.audioProcess;
  out.prepare = api.audioPrepare;
  out.reset = api.audioReset;
  return out;
}
