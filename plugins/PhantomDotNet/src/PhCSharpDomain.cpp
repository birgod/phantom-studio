#include "PhCSharpDomain.hpp"

#include "PhCSharpInstance.hpp"
#include "PhDotNetBridge.hpp"

#include <PhLog.hpp>
#include <PhTypeRegistry.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>

namespace fs = std::filesystem;

#ifndef PH_DOTNET_CLI
#define PH_DOTNET_CLI ""
#endif

namespace {

const std::string kLanguageName = "csharp";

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
  return PhTypeRegistry::getTypeByName(name);
}

} // namespace

PhCSharpDomain::PhCSharpDomain(std::string projectRoot)
    : _projectRoot(std::move(projectRoot)),
      _project(PH_DOTNET_CLI, _projectRoot,
               (fs::path(_projectRoot) / ".phantom" / "csharp").string()) {}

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
  if (source.path.empty())
    _project.stageSource(source.id, source.code);

  // Remember the module even if it declares nothing: it may exist only to be
  // referenced by another, and forgetting it would drop it from the next build.
  _modules.try_emplace(source.id);
}

bool PhCSharpDomain::prepareBuild(bool wait) {
  if (!_dirty && !_building.valid())
    return true;

  if (!_building.valid()) {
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
    return true;
  }

  std::string diagnostic;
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

  if (!_lastDiagnostic.empty())
    return PhScriptModuleResult::fail(_lastDiagnostic);

  return PhScriptModuleResult::ok(source.id, classesOf(source.id));
}

bool PhCSharpDomain::unloadModule(const std::string &moduleId) {
  auto it = _modules.find(moduleId);
  if (it == _modules.end())
    return false;

  _modules.erase(it);
  _sourceHashes.erase(moduleId);
  _project.unstageSource(moduleId);

  // The remaining scripts still have to compile without it.
  _dirty = true;
  prepareBuild(true);
  if (!_lastDiagnostic.empty())
    PH_LOG_WARN("DotNet: rebuilding after unloading {} failed\n{}", moduleId,
                _lastDiagnostic);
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

  const int64_t handle = bridge->createInstance(className.c_str(), host);
  if (!handle) {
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

  char *described = bridge->loadScripts(assemblyPath.c_str());
  const std::string json = described ? described : "";
  bridge->freeString(described);

  nlohmann::json parsed = nlohmann::json::parse(json, nullptr, false);
  if (parsed.is_discarded()) {
    diagnostic = "The script assembly could not be described";
    return false;
  }
  if (parsed.contains("error")) {
    diagnostic = parsed["error"].get<std::string>();
    return false;
  }

  // Every module is re-described at once, because one assembly is what the
  // compiler produced. Clearing first means a class deleted from a file
  // disappears here too.
  for (auto &[moduleId, classes] : _modules)
    classes.clear();

  for (const auto &entry : parsed.value("classes", nlohmann::json::array())) {
    PhScriptClass declared;
    declared.name = entry.value("name", "");
    declared.baseTypeName = entry.value("baseTypeName", "");
    declared.moduleId = moduleIdForSource(entry.value("sourceFile", ""));
    if (!declared.isValid() || declared.moduleId.empty())
      continue;

    for (const auto &member :
         entry.value("properties", nlohmann::json::array())) {
      PhScriptProperty property;
      property.name = member.value("name", "");
      property.type = resolveMemberType(member.value("type", ""));
      if (property.name.empty() || !property.type)
        continue;
      declared.properties.push_back(std::move(property));
    }
    for (const auto &member : entry.value("methods", nlohmann::json::array())) {
      PhScriptMethod method;
      method.name = member.value("name", "");
      method.parameterCount = member.value("parameterCount", 0);
      if (!method.name.empty())
        declared.methods.push_back(std::move(method));
    }

    _modules[declared.moduleId].push_back(std::move(declared));
  }

  _lastDiagnostic.clear();
  diagnostic.clear();
  return true;
}

std::string
PhCSharpDomain::moduleIdForSource(const std::string &sourceFile) const {
  if (sourceFile.empty())
    return {};

  std::error_code ec;
  const fs::path path = fs::weakly_canonical(fs::path(sourceFile), ec);
  const fs::path resolved = ec ? fs::path(sourceFile) : path;

  // A staged file is named for its module; one in the asset tree is identified
  // by where it sits, which is the same rule every other language here follows.
  for (const fs::path &root :
       {fs::path(_project.stagedPathFor("")).parent_path(),
        fs::path(_projectRoot) / "assets"}) {
    const fs::path relative = fs::relative(resolved, root, ec);
    if (ec || relative.empty() || *relative.begin() == "..")
      continue;
    fs::path id = relative;
    id.replace_extension();
    return id.generic_string();
  }
  return {};
}
