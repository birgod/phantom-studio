#include "PhGoPackages.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <core/PhString.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scripting/PhScriptPackageServer.hpp>
#include <scripting/PhScriptPackageTool.hpp>
#include <serialization/PhArchive.hpp>
#include <settings/PhSettingsMeta.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhGoProject.hpp"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string_view>

namespace fs = std::filesystem;

namespace {

PhGoPackages *gCurrent = nullptr;

bool allOf(const std::string &text, std::string_view extra) {
  return std::ranges::all_of(text, [extra](char c) {
    return PhString::isAsciiAlnum(c) || extra.find(c) != std::string_view::npos;
  });
}

// A module path: "github.com/google/uuid".
bool isModule(const std::string &text) {
  return !text.empty() && PhString::isAsciiAlnum(text.front()) &&
         !text.ends_with('/') && allOf(text, "-._~/") &&
         text.find("..") == std::string::npos &&
         text.find("//") == std::string::npos;
}

// The module the scripts are, and the one they are built with.
bool isOurs(const std::string &name) {
  const std::string first = name.substr(0, name.find('/'));
  return first == "phantom" || first == "project";
}

// What is wrong with the first package go cannot be given, or empty.
std::string problemOf(const PhScriptPackageJob &job) {
  for (const PhScriptPackage &package : job.packages) {
    if (!isModule(package.name) || isOurs(package.name))
      return "'" + package.name +
             "' is not a module path, as in github.com/google/uuid";
    if (!allOf(package.version, "-._+<>=/"))
      return "'" + package.version + "' is not a version of " + package.name +
             ", as in v1.6.0 or v1";
    if (!package.features.empty())
      return package.name + ": a Go module has no features";
    if (package.source.empty() || job.indexes.find(package.source))
      continue;
    const fs::path source(package.source);
    std::error_code ec;
    if (source.is_absolute() ||
        package.source.find("..") != std::string::npos ||
        package.source.find_first_of("\"`\\\n\r\t") != std::string::npos ||
        !fs::exists(job.project / source / "go.mod", ec))
      return package.name + ": its source, '" + package.source +
             "', is neither one of the project's proxies nor a folder of the "
             "project with a go.mod";
  }
  return {};
}

PhScriptPackageStatus failed(std::string message, std::string output = {}) {
  return phScriptPackagesFailed("Go", std::move(message), std::move(output));
}

} // namespace

void PhGoPackageSettings::applied() {
  auto *packages = PhGoPackages::current();
  if (!packages)
    return;
  if (auto *server =
          PhEngine::instance().findSubsystem<PhScriptPackageServer>())
    server->sync(packages->language());
}

PhGoPackages::PhGoPackages(std::string go, std::string runtimeDir)
    : _go(std::move(go)), _runtimeDir(std::move(runtimeDir)) {
  gCurrent = this;
}

PhGoPackages::~PhGoPackages() {
  if (gCurrent == this)
    gCurrent = nullptr;
}

PhGoPackages *PhGoPackages::current() { return gCurrent; }

std::vector<PhScriptPackageIndex> PhGoPackages::indexes() const {
  const auto *settings = PhSettingsServer::section<PhGoPackageSettings>();
  return settings ? settings->indexes : std::vector<PhScriptPackageIndex>{};
}

std::vector<PhScriptPackage> PhGoPackages::packages() const {
  const auto *settings = PhSettingsServer::section<PhGoPackageSettings>();
  return settings ? settings->packages : std::vector<PhScriptPackage>{};
}

bool PhGoPackages::setPackages(const std::vector<PhScriptPackage> &packages) {
  auto *server = PhEngine::instance().findSubsystem<PhSettingsServer>();
  PhTypeInfo *type = PhTypeRegistry::getType<PhGoPackageSettings>();
  if (!server ||
      !server->setValue(
          type, "packages",
          PhVariant(std::make_shared<std::vector<PhScriptPackage>>(packages))))
    return false;
  if (PhEngine::instance().project())
    server->saveScope(PhSettingsScope::Project);
  return true;
}

bool PhGoPackages::upToDate(const PhScriptPackageJob &job) {
  if (job.packages.empty())
    return true;
  const PhGoProject project(_go, job.project.string(), _runtimeDir);
  // Nothing to fetch with, so nothing that waits for a yes.
  if (!project.canBuild())
    return true;
  const std::string lock = project.lockText();
  return !job.resolve && !lock.empty() &&
         project.fetchedText() ==
             PhGoProject::fetchedTextOf(job.packages, lock);
}

PhScriptPackageStatus PhGoPackages::sync(const PhScriptPackageJob &job,
                                         std::stop_token stop,
                                         const Progress &progress) {
  PhScriptPackageStatus status;
  PhGoProject project(_go, job.project.string(), _runtimeDir);

  if (job.packages.empty()) {
    const bool had = !project.fetchedText().empty();
    if (!project.clearPackages())
      return failed("Cannot write go.mod into " + project.projectRoot());
    if (had)
      phRebuildScripts("go");
    status.diagnostic = PhDiagnostic::ok("No packages");
    return status;
  }
  // Where nothing can fetch -- an export -- the modules are the ones the
  // project's build was made with.
  if (!project.canBuild()) {
    const std::string prebuilt = project.prebuiltPackagesText();
    if (PhGoProject::packagesOfRecord(prebuilt) != job.packages)
      return failed("There is no go here to fetch the modules with, and the "
                    "project's build was made with others");
    status.locked = PhGoProject::lockedOf(prebuilt);
    status.diagnostic = PhDiagnostic::ok("Built into the project's build");
    return status;
  }
  if (const std::string problem = problemOf(job); !problem.empty())
    return failed(problem);
  if (const std::string problem = job.indexes.problem(); !problem.empty())
    return failed(problem);

  if (!upToDate(job)) {
    progress(job.resolve ? PhScriptPackageState::Resolving
                         : PhScriptPackageState::Installing,
             job.resolve ? "Working out versions" : "Fetching");
    const PhScriptToolResult fetched =
        project.fetch(job.packages, job.indexes, job.resolve, stop);
    if (fetched.stopped)
      return status;
    if (fetched.code != 0)
      return failed("go could not fetch the modules",
                    job.indexes.redacted(fetched.output));
    if (!project.setFetched(job.packages, project.lockText()))
      return failed("Cannot write into " + project.buildRoot());
    phRebuildScripts("go");
    PH_LOG_INFO("Go: the project's modules are fetched");
  }
  status.locked = PhGoProject::lockedOf(project.lockText());
  status.diagnostic = PhDiagnostic::ok("Installed");
  return status;
}

std::vector<std::string>
PhGoPackages::versions(const std::string &name,
                       const PhScriptPackageIndexes &indexes,
                       std::string &error) {
  if (!isModule(name)) {
    error = "'" + name + "' is not a module path, as in github.com/google/uuid";
    return {};
  }
  if (error = indexes.problem(); !error.empty())
    return {};
  // go asks as it would to fetch it: a proxy, or the repository itself.
  // Outside any project, whose go.mod it would read first.
  // Nothing is installed by it, so the public checksum database is not told of
  // a company's module; go checks the sums when it is.
  const std::string outside = fs::temp_directory_path().string();
  PhScriptToolOptions options{.environment = {{"GO111MODULE", "on"},
                                              {"GONOSUMDB", "*"},
                                              {"GOFLAGS", "-mod=mod"},
                                              {"GOWORK", "off"},
                                              {"GOTOOLCHAIN", "local"}},
                              .directory = outside,
                              .keepLines = 0,
                              .timeout = std::chrono::seconds(60)};
  if (!indexes.list.empty()) {
    const PhScriptToolResult machine =
        phRunScriptTool(_go, {"env", "GOPROXY"}, {}, options);
    const auto proxies = PhGoProject::proxiesOf(
        indexes, machine.output.substr(0, machine.output.find('\n')));
    options.environment.insert(options.environment.end(), proxies.begin(),
                               proxies.end());
  }
  const PhScriptToolResult said = phRunScriptTool(
      _go, {"list", "-m", "-versions", "-json", name + "@latest"}, {}, options);
  // It may say what it downloads first.
  const size_t json = said.output.find('{');
  bool ok = false;
  const PhArchive module = PhArchive::fromJson(
      json == std::string::npos ? std::string() : said.output.substr(json),
      &ok);
  if (said.code != 0 || !ok) {
    error = indexes.redacted(said.output);
    if (error.empty())
      error = "go said nothing of " + name;
    return {};
  }
  std::vector<std::string> versions;
  for (const PhArchive &version : module["Versions"].elements())
    versions.push_back(version.asString());
  std::ranges::reverse(versions);
  // One nobody tagged is known by its latest commit.
  if (versions.empty())
    versions.push_back(module.value("Version", ""));
  return versions;
}

PH_REGISTRATION {
  PhType<PhGoPackageSettings>("GoPackageSettings")
      .module("Go")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "Project")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Scripting")
      .typeMeta(PhMeta::Description,
                "The modules the project's Go scripts depend on.")
      .property("packages", &PhGoPackageSettings::packages)
      .meta(PhMeta::Label, "Go Modules")
      .meta(PhMeta::Description,
            "Modules for the project's Go scripts, by module path "
            "(github.com/google/uuid). go settles their versions into go.mod "
            "and go.sum at the project root -- commit them -- and builds them "
            "into the scripts' library. A version is v1.6.0, v1 for the "
            "newest of it, a branch or a commit. A source is one of the "
            "proxies by name, or a folder of the project with a go.mod")
      .property("indexes", &PhGoPackageSettings::indexes)
      .meta(PhMeta::Label, "Go Module Proxies")
      .meta(PhMeta::Description,
            "The project's own module proxies (GOPROXY), asked before the "
            "public one. A module whose source names one comes from it, and "
            "it and its neighbours are not asked of the public checksum "
            "database; one that replaces the default is asked instead of the "
            "public one, a mirror. go sends a secret over https only");
}
