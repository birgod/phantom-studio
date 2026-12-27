#include "scripting/PhScriptLibraryDomain.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "os/PhFilePath.hpp"
#include "plugin/PhPluginServer.hpp"
#include "scripting/PhScriptDescription.hpp"
#include "scripting/PhScriptInterop.hpp"
#include "scripting/PhScriptLibraryInstance.hpp"
#include "serialization/PhArchive.hpp"

#include <chrono>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>

namespace fs = std::filesystem;

namespace {

size_t loadedPlugins() {
  const auto *plugins = PhEngine::instance().findSubsystem<PhPluginServer>();
  return plugins ? plugins->loadedPluginCount() : 0;
}

// One spelling of a path, so the same file is one key however it was written.
// A resource stores a shortened one ("assets://Spinner.rs"), a compiler reports
// an absolute one.
std::string canonicalFile(const std::string &path) {
  std::error_code ec;
  const fs::path resolved = fs::weakly_canonical(PhFilePath::resolve(path), ec);
  return (ec ? PhFilePath::resolve(path) : resolved).generic_string();
}

} // namespace

PhScriptLibraryDomain::PhScriptLibraryDomain(
    std::unique_ptr<PhScriptLibraryProject> project)
    : _project(std::move(project)) {}

PhScriptLibraryDomain::~PhScriptLibraryDomain() = default;

const std::string &PhScriptLibraryDomain::languageName() const {
  return _project->language();
}

void PhScriptLibraryDomain::stageModule(const PhScriptModuleSource &source) {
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
    _project->stageSource(source.id, source.code);
    _moduleForFile[canonicalFile(_project->stagedPathFor(source.id))] =
        source.id;
  } else {
    _moduleForFile[canonicalFile(source.path)] = source.id;
  }

  // Remember the module even if it declares nothing: it may exist only to be
  // referenced by another.
  _modules.try_emplace(source.id);
  _stagingModuleId = source.id;
}

std::string PhScriptLibraryDomain::stagedLibraryPath() {
  const fs::path directory = fs::path(_project->buildRoot()) / "live";
  std::error_code ec;
  fs::create_directories(directory, ec);
  ++_generation;
  const fs::path built(_project->libraryPath());
  return (directory / std::format("{}.{}{}", built.stem().string(), _generation,
                                  built.extension().string()))
      .string();
}

std::vector<std::string> PhScriptLibraryDomain::buildFiles() const {
  std::vector<std::string> files;
  for (const fs::path &file : _project->buildInputs())
    files.push_back(file.string());
  return files;
}

bool PhScriptLibraryDomain::prepareBuild(bool wait) {
  // A fetch changed what the scripts depend on: the same sources build into
  // something else now.
  if (!_building.valid()) {
    std::string fetched = _project->fetchedText();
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
      if (!_project->writeApi())
        PH_LOG_WARN("{}: could not write the generated engine API under {}",
                    _project->displayName(), _project->buildRoot());
    }

    // Nothing to compile: the library on disk was built from exactly these
    // files and none of them has changed. Building anyway spends the
    // toolchain's own startup on every launch of the editor.
    //
    // Where nothing can build, the library that came with the project is the
    // answer if it was built from these scripts.
    const bool upToDate = _project->isUpToDate();
    const bool prebuilt =
        !upToDate && !_project->canBuild() && _project->prebuiltMatches();
    if (upToDate || prebuilt) {
      _dirty = false;
      if (prebuilt)
        PH_LOG_INFO("{}: nothing here builds the scripts; they run as the "
                    "project's build has them",
                    _project->displayName());
      std::string diagnostic;
      if (!describe(prebuilt ? _project->prebuiltLibraryPath()
                             : _project->libraryPath(),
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
        std::async(std::launch::async, [this] { return _project->build(); });
  }

  if (!wait &&
      _building.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    return false;

  const PhScriptLibraryProject::BuildResult built = _building.get();
  _building = {};
  notifyBuilt(built.success);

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
                   _project->displayName() + ": " + item.message);
  } else if (!built.diagnostic.empty()) {
    PH_LOG_WARN("{}: the scripts built with warnings:\n{}",
                _project->displayName(), built.diagnostic);
  }

  std::string diagnostic;
  _lastDiagnostics.clear();
  if (!describe(built.libraryPath, diagnostic))
    _lastDiagnostic = diagnostic;
  return true;
}

PhScriptModuleResult
PhScriptLibraryDomain::loadModule(const PhScriptModuleSource &source) {
  if (source.id.empty())
    return PhScriptModuleResult::fail("A module needs an id");

  stageModule(source);
  // Whoever calls this directly -- dropping a script on a node, opening one --
  // asked for the answer now, so a build it needs is waited for. The polling
  // path has already had prepareBuild() return true by the time it gets here.
  // A build already under way began without what was staged since: it is waited
  // for, and then the one that has it.
  const bool older = _building.valid() && _dirty;
  prepareBuild(true);
  if (older)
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

bool PhScriptLibraryDomain::unloadModule(const std::string &moduleId) {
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
  _project->unstageSource(moduleId);

  // The remaining scripts still have to compile without it -- in the next
  // build, not one of its own: the orphan sweep calls this from inside
  // prepareBuild(), and nothing needs the library without it sooner. Unloaded
  // through the server, its classes are undefined already, so what the old
  // library still holds of it is unreachable.
  _dirty = true;
  return true;
}

std::vector<std::string> PhScriptLibraryDomain::moduleIds() const {
  std::vector<std::string> ids;
  ids.reserve(_modules.size());
  for (const auto &[id, classes] : _modules)
    ids.push_back(id);
  return ids;
}

std::vector<PhScriptClass>
PhScriptLibraryDomain::classesOf(const std::string &moduleId) const {
  auto it = _modules.find(moduleId);
  return it == _modules.end() ? std::vector<PhScriptClass>() : it->second;
}

std::unique_ptr<PhScriptInstance>
PhScriptLibraryDomain::instantiate(const std::string &className,
                                   PhObject *host) {
  if (!_library) {
    PH_LOG_WARN("{}: no compiled scripts to build '{}' from",
                _project->displayName(), className);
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
    PH_LOG_WARN("{}: no script class named '{}'", _project->displayName(),
                className);
    return nullptr;
  }

  // Lent for the call: the script object keeps a handle of its own to its host,
  // not the pointer, so it reaches the host only while the host is there
  // (PhScriptHandle) -- also from a job that outlives the instance.
  const PhScriptWatch watched(host);
  const uint64_t handle =
      _library->api().create(className.c_str(), watched.get());
  if (!handle) {
    PH_LOG_WARN("{}: could not construct '{}'", _project->displayName(),
                className);
    return nullptr;
  }
  return std::make_unique<PhScriptLibraryInstance>(_library, handle,
                                                   *description, host);
}

bool PhScriptLibraryDomain::describe(const std::string &libraryPath,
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

  std::shared_ptr<PhScriptLibrary> library =
      PhScriptLibrary::load(live, _project->libraryKind(), diagnostic);
  if (!library)
    return false;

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

  // Every module at once: one library is what the compiler produced. A class
  // deleted from a file disappears here too.
  for (auto &[moduleId, classes] : _modules)
    classes.clear();

  PhScriptDescription description =
      phReadScriptDescription(parsed, languageName());

  // The enums belong to the library rather than to any one file, so they are
  // filed under the language and reported whole with every module -- which is
  // what lets the server retract one that a script no longer declares.
  _enums = std::move(description.enums);

  for (auto &[declared, sourceFile, defaults] : description.classes) {
    // The fallbacks are for a class whose file is not under the asset tree.
    declared.moduleId = moduleIdForSource(sourceFile);
    if (declared.moduleId.empty()) {
      const auto known = _moduleForClass.find(declared.name);
      declared.moduleId =
          known != _moduleForClass.end() ? known->second : _stagingModuleId;
    }
    if (!declared.isValid() || declared.moduleId.empty())
      continue;
    _moduleForClass[declared.name] = declared.moduleId;
    _modules[declared.moduleId].push_back(std::move(declared));
  }

  _lastDiagnostic.clear();
  diagnostic.clear();
  return true;
}

bool PhScriptLibraryDomain::takeInstancesInvalidated() {
  const bool invalidated = _instancesInvalidated;
  _instancesInvalidated = false;
  return invalidated;
}

std::string
PhScriptLibraryDomain::moduleIdForSource(const std::string &sourceFile) const {
  if (sourceFile.empty())
    return {};

  // A library built to run wherever its project is names its files from there.
  fs::path named(sourceFile);
  if (named.is_relative())
    named = fs::path(_project->projectRoot()) / named;
  const std::string file = canonicalFile(named.string());

  // The id the file was loaded under, when it was loaded at all.
  const auto known = _moduleForFile.find(file);
  if (known != _moduleForFile.end())
    return known->second;

  // Otherwise it is one the asset tree holds that nobody has asked about --
  // the whole tree compiles together, so its classes exist and are worth
  // keeping. Its place in the tree names it until something claims it.
  std::error_code ec;
  const fs::path relative = fs::relative(
      fs::path(file), fs::path(_project->projectRoot()) / "assets", ec);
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

struct AudioBinding {
  std::shared_ptr<PhScriptLibrary> library;
  std::string className;
};

AudioBinding *makeBinding(std::shared_ptr<PhScriptLibrary> library,
                          std::string className) {
  static std::vector<std::unique_ptr<AudioBinding>> bindings;
  static std::mutex mutex;
  std::lock_guard lock(mutex);
  for (const auto &existing : bindings)
    if (existing->library == library && existing->className == className)
      return existing.get();
  bindings.push_back(std::make_unique<AudioBinding>(
      AudioBinding{std::move(library), std::move(className)}));
  return bindings.back().get();
}

void *audioCreateThunk(void *context, int sampleRate, int blockSize,
                       int inputChannels, int outputChannels) {
  auto *binding = static_cast<AudioBinding *>(context);
  if (!binding || !binding->library->api().audioCreate)
    return nullptr;
  return binding->library->api().audioCreate(binding->className.c_str(),
                                             sampleRate, blockSize,
                                             inputChannels, outputChannels);
}

} // namespace

PhAudioNativeProcessorApi
PhScriptLibraryDomain::audioProcessorApi(const std::string &className) {
  if (!_library || !_library->api().audioIsProcessor)
    return {};
  const PhScriptLibraryApi &api = _library->api();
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
