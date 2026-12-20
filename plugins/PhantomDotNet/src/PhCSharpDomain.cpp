#include "PhCSharpDomain.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginServer.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scripting/PhScriptStubGenerator.hpp>
#include <serialization/PhArchive.hpp>
#include "PhCSharpInstance.hpp"
#include "PhDotNetBridge.hpp"
#include "PhDotNetInterop.hpp"

#include <filesystem>
#include <map>

namespace fs = std::filesystem;

#ifndef PH_DOTNET_CLI
#define PH_DOTNET_CLI ""
#endif

namespace {

const std::string kLanguageName = "csharp";

size_t loadedPlugins() {
  const auto *plugins = PhEngine::instance().findSubsystem<PhPluginServer>();
  return plugins ? plugins->loadedPluginCount() : 0;
}

// One spelling of a path, so the same file is one key however it was written.
//
// Engine paths arrive shortened ("assets://Spinner.cs") because that is what a
// resource stores, while the compiler reports absolute ones -- so this resolves
// before canonicalising, or the two forms of the same file would never meet.
//
// A string, not a path: on Windows a path's native form is wide, and this is a
// map key rather than something to walk.
std::string canonicalFile(const std::string &path) {
  std::error_code ec;
  const fs::path resolved = fs::weakly_canonical(PhFilePath::resolve(path), ec);
  return (ec ? PhFilePath::resolve(path) : resolved).generic_string();
}

// The engine's own name for a script member type, as the managed side reports
// it. Unresolvable ones are left null and the member is skipped rather than
// guessed at, which is what PhScriptProperty asks for.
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

// What the class says the member starts as, in the engine's own value type.
// Absent or null becomes a zero of the right kind rather than nothing at all:
// a property with no value has no type to show, and the editor would have
// nothing to offer for it.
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

// A value the managed side produced: read it, then give its strings back to
// the allocator that made them.
PhVariant takeManaged(PhDotNetValue value) {
  PhVariant result = phFromDotNetValue(value);
  phFreeManagedValue(value);
  return result;
}

// Editor hints, in whatever shape the attribute wrote them. Not checked
// against a list of known keys: native properties are not either, and a panel
// that learns a new hint should not need this to change.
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

PhCSharpDomain::PhCSharpDomain(std::string projectRoot)
    : _projectRoot(std::move(projectRoot)),
      _project(PH_DOTNET_CLI, _projectRoot,
               PhCSharpProject::buildRootOf(_projectRoot)) {}

const std::string &PhCSharpDomain::languageName() const {
  return kLanguageName;
}

void PhCSharpDomain::stageModule(const PhScriptModuleSource &source) {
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
  //
  // Either way the file is remembered against the id the caller used, because
  // that is the id it will ask for its classes back under. Deriving one from
  // the path instead would invent a name nobody else uses -- an asset-backed
  // script is "asset:<id>" to the rest of the engine, not "scripts/Spinner".
  if (source.path.empty()) {
    _project.stageSource(source.id, source.code);
    _moduleForFile[canonicalFile(_project.stagedPathFor(source.id))] =
        source.id;
  } else {
    _moduleForFile[canonicalFile(source.path)] = source.id;
  }

  // Remember the module even if it declares nothing: it may exist only to be
  // referenced by another, and forgetting it would drop it from the next build.
  _modules.try_emplace(source.id);
  _stagingModuleId = source.id;
}

bool PhCSharpDomain::prepareBuild(bool wait) {
  // A restore changed what the scripts reference: the same sources build
  // into something else now.
  if (!_building.valid()) {
    std::string restored = _project.restoredText();
    if (restored != _restoredSeen) {
      _restoredSeen = std::move(restored);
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
    // The engine API this project compiles against, refreshed on the calling
    // thread before the compiler starts, and at the one moment it is known to
    // be needed: a plugin loaded a second ago has to be in it.
    if (_apiPlugins != plugins) {
      _apiPlugins = plugins;
      if (!PhScriptStubGenerator::writeCSharp(_projectRoot))
        PH_LOG_WARN("DotNet: could not write the generated engine API under {}",
                    PhScriptStubGenerator::csharpApiPath(_projectRoot));
    }

    // Nothing to compile: the assembly on disk was built from exactly these
    // files and none of them has changed. Building anyway spends MSBuild's own
    // startup, on every launch of the editor, to arrive at the file that is
    // already there.
    //
    // Where nothing can build, the assembly that came with the project is the
    // answer if it was built from these scripts.
    const bool upToDate = _project.isUpToDate();
    const bool prebuilt =
        !upToDate && !_project.canBuild() && _project.prebuiltMatches();
    if (upToDate || prebuilt) {
      _dirty = false;
      if (prebuilt)
        PH_LOG_INFO("DotNet: no .NET SDK here; the scripts run as the "
                    "project's build has them");
      std::string diagnostic;
      if (!describe(_project.assemblyPath(), diagnostic))
        _lastDiagnostic = diagnostic;
      _lastDiagnostics.clear();
      return true;
    }

    // Cleared before the compiler starts, not after: an edit arriving mid-build
    // must leave it set so the next call builds again rather than trusting an
    // assembly that predates the edit.
    _dirty = false;
    _building =
        std::async(std::launch::async, [this] { return _project.build(); });
  }

  if (!wait &&
      _building.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    return false;

  const PhCSharpProject::BuildResult built = _building.get();
  _building = {};

  if (!built.success) {
    // Finished, just not well. The previous definitions stay exactly as they
    // were: a typo must not take a running scene down with it.
    _lastDiagnostic = built.diagnostic;
    _lastDiagnostics = built.diagnostics;
    return true;
  }

  std::string diagnostic;
  _lastDiagnostics.clear();
  if (!describe(built.assemblyPath, diagnostic))
    _lastDiagnostic = diagnostic;
  return true;
}

PhScriptModuleResult
PhCSharpDomain::loadModule(const PhScriptModuleSource &source) {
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

bool PhCSharpDomain::unloadModule(const std::string &moduleId) {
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
  _project.unstageSource(moduleId);
  if (_stagingModuleId == moduleId)
    _stagingModuleId.clear();

  // The remaining scripts still have to compile without it -- in the next
  // build, not one of its own: the orphan sweep calls this from inside
  // prepareBuild(), and nothing needs the assembly without it sooner. Unloaded
  // through the server, its classes are undefined already, so what the old
  // assembly still holds of it is unreachable.
  _dirty = true;
  return true;
}

std::vector<std::string> PhCSharpDomain::moduleIds() const {
  std::vector<std::string> ids;
  ids.reserve(_modules.size());
  for (const auto &[id, classes] : _modules)
    ids.push_back(id);
  return ids;
}

std::vector<PhScriptClass>
PhCSharpDomain::classesOf(const std::string &moduleId) const {
  auto it = _modules.find(moduleId);
  return it == _modules.end() ? std::vector<PhScriptClass>() : it->second;
}

std::unique_ptr<PhScriptInstance>
PhCSharpDomain::instantiate(const std::string &className, PhObject *host) {
  auto *bridge = phDotNetBridge();
  if (!bridge || !bridge->isReady())
    return nullptr;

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
    PH_LOG_WARN("DotNet: no script class named '{}'", className);
    return nullptr;
  }

  // The instance keeps a handle to its host, not the pointer: `this` can be
  // kept by the script past the host (PhScriptHandle).
  void *watched = phDotNetWatch(host);
  const int64_t handle = bridge->createInstance(className.c_str(), watched);
  if (!handle) {
    phDotNetHostApi()->releaseObject(watched);
    PH_LOG_WARN("DotNet: could not construct '{}'", className);
    return nullptr;
  }
  return std::make_unique<PhCSharpInstance>(handle, *description);
}

bool PhCSharpDomain::describe(const std::string &assemblyPath,
                              std::string &diagnostic) {
  auto *bridge = phDotNetBridge();
  if (!bridge || !bridge->isReady()) {
    diagnostic = "The .NET bridge is not available";
    return false;
  }

  // Loading the new assembly drops the context the old objects lived in.
  _instancesInvalidated = true;
  char *described = bridge->loadScripts(assemblyPath.c_str());
  const std::string json = described ? described : "";
  bridge->freeString(described);

  bool ok = false;
  const PhArchive parsed = PhArchive::fromJson(json, &ok);
  if (!ok) {
    diagnostic = "The script assembly could not be described";
    return false;
  }
  if (const PhArchive *error = parsed.find("error")) {
    diagnostic = error->isString() ? error->asString() : error->toJson();
    return false;
  }

  // Every module is re-described at once, because one assembly is what the
  // compiler produced. Clearing first means a class deleted from a file
  // disappears here too.
  for (auto &[moduleId, classes] : _modules)
    classes.clear();

  // The enums belong to the assembly rather than to any one file, so they are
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
    // A class with no executable code has no location at all: the debug
    // information records where *methods* are, and a class that is only
    // declarations has none. `[Export] public PhResource? Clip;` and nothing
    // else is exactly that shape, and being filed under no module made it
    // silently invisible -- the load succeeded and the class was simply not
    // there. Fall back to where it was filed last, then to what is being
    // loaded, which for a file with one class is the same answer.
    if (declared.moduleId.empty()) {
      const auto known = _moduleForClass.find(declared.name);
      declared.moduleId =
          known != _moduleForClass.end() ? known->second : _stagingModuleId;
    }
    if (!declared.isValid() || declared.moduleId.empty())
      continue;
    _moduleForClass[declared.name] = declared.moduleId;

    const int64_t defaults = entry.value("defaults", int64_t{0});
    for (const auto &member : entry["properties"].elements()) {
      PhScriptProperty property;
      property.name = member.value("name", "");
      property.type = resolveMemberType(member.value("type", ""));
      if (property.name.empty() || !property.type)
        continue;
      property.enumName = member.value("enumName", "");
      // A value default (a Vector2f) is a handle, not something JSON can
      // carry, so it is read from the throwaway object the same way any member
      // is read -- and copied, because that object is about to be dropped.
      property.defaultValue =
          member["default"].isNull() && defaults != 0
              ? phCopyEngineValue(takeManaged(
                    bridge->instanceGet(defaults, property.name.c_str())))
              : defaultValueOf(member["default"], property.type);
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
    if (defaults != 0)
      bridge->destroyInstance(defaults);
  }

  _lastDiagnostic.clear();
  diagnostic.clear();
  return true;
}

bool PhCSharpDomain::takeInstancesInvalidated() {
  const bool invalidated = _instancesInvalidated;
  _instancesInvalidated = false;
  return invalidated;
}

std::string
PhCSharpDomain::moduleIdForSource(const std::string &sourceFile) const {
  if (sourceFile.empty())
    return {};

  // The id the file was loaded under, when it was loaded at all.
  const auto known = _moduleForFile.find(canonicalFile(sourceFile));
  if (known != _moduleForFile.end())
    return known->second;

  // Otherwise it is a .cs the asset tree holds that nobody has asked about --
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
