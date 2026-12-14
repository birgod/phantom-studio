#include "PhRustPackages.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <network/PhHttpClient.hpp>
#include <os/PhFile.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scripting/PhScriptDomain.hpp>
#include <scripting/PhScriptPackageServer.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <serialization/PhArchive.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhRustProject.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <sstream>
#include <string_view>

namespace fs = std::filesystem;

namespace {

PhRustPackages *gCurrent = nullptr;

std::string readText(const std::string &path) {
  PhFile file(path);
  return file.open(PhFile::ReadOnly | PhFile::Text) ? file.readAll()
                                                    : std::string();
}

bool isControl(char c) { return static_cast<unsigned char>(c) < 0x20; }

bool allOf(const std::string &text, std::string_view extra) {
  return std::ranges::all_of(text, [extra](char c) {
    return std::isalnum(static_cast<unsigned char>(c)) ||
           extra.find(c) != std::string_view::npos;
  });
}

// A crate name, as crates.io allows them.
bool isName(const std::string &text) {
  return !text.empty() && std::isalpha(static_cast<unsigned char>(text[0])) &&
         allOf(text, "_-");
}

// The crates of the plugin's own and the scripts' crate.
bool isOurs(const std::string &name) {
  return name == "phantom" || name == "phantom-macro" ||
         name == "phantom_engine" || name == "phantom_scripts";
}

// The first package cargo must not be given, or empty. The names of ours are
// taken: a second crate of the name would not resolve.
std::string invalidOf(const std::vector<PhScriptPackage> &packages) {
  for (const auto &package : packages) {
    const bool ours = isOurs(package.name);
    const bool featuresOk =
        std::ranges::all_of(package.features, [](const std::string &feature) {
          return !feature.empty() && allOf(feature, "_-+./");
        });
    if (!isName(package.name) || ours || !featuresOk ||
        !allOf(package.version, ".*^~<>=, -+") ||
        std::ranges::any_of(package.source, isControl) ||
        package.source.find('\t') != std::string::npos)
      return package.name.empty() ? std::string("(no name)") : package.name;
  }
  return {};
}

// What Cargo.lock pins, but for ours.
std::vector<PhScriptPackageVersion> lockedOf(const std::string &lockText) {
  std::vector<PhScriptPackageVersion> out;
  if (lockText.empty())
    return out;
  const PhArchive lock = PhArchive::parse(lockText, PhArchive::Format::TOML);
  if (const PhArchive *packages = lock.find("package"))
    for (const PhArchive &package : packages->elements())
      if (!isOurs(package.value("name", "")))
        out.push_back(
            {package.value("name", ""), package.value("version", "")});
  return out;
}

// Scripts depend on what was just fetched once they build again.
void rebuildScripts() {
  PhEngine::getInstance().post([] {
    auto *scripting =
        PhEngine::getInstance().findSubsystem<PhScriptingServer>();
    if (!scripting || !scripting->hasLanguage("rust"))
      return;
    if (auto domain = scripting->domain("rust"))
      for (const std::string &moduleId : domain->moduleIds())
        scripting->queueReload(moduleId);
  });
}

PhScriptPackageStatus failed(std::string message, std::string output) {
  PhScriptPackageStatus status;
  status.state = PhScriptPackageState::Failed;
  status.diagnostic = PhDiagnostic::error(std::move(message));
  status.output = std::move(output);
  PH_LOG_ERROR("Rust: {}\n{}", status.diagnostic.message, status.output);
  return status;
}

// Where the sparse index keeps a crate: "se/rd/serde", "3/r/rand".
std::string indexPathOf(std::string name) {
  std::ranges::transform(name, name.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  switch (name.size()) {
  case 1:
    return "/1/" + name;
  case 2:
    return "/2/" + name;
  case 3:
    return "/3/" + name.substr(0, 1) + "/" + name;
  default:
    return "/" + name.substr(0, 2) + "/" + name.substr(2, 2) + "/" + name;
  }
}

} // namespace

void PhRustPackageSettings::applied() {
  auto *packages = PhRustPackages::current();
  if (!packages)
    return;
  if (auto *server =
          PhEngine::getInstance().findSubsystem<PhScriptPackageServer>())
    server->sync(packages->language());
}

PhRustPackages::PhRustPackages(std::string cargo, std::string crateDir)
    : _cargo(std::move(cargo)), _crateDir(std::move(crateDir)) {
  gCurrent = this;
}

PhRustPackages::~PhRustPackages() {
  if (gCurrent == this)
    gCurrent = nullptr;
}

PhRustPackages *PhRustPackages::current() { return gCurrent; }

std::vector<PhScriptPackage> PhRustPackages::packages() const {
  const auto *settings = PhSettingsServer::section<PhRustPackageSettings>();
  return settings ? settings->packages : std::vector<PhScriptPackage>{};
}

bool PhRustPackages::setPackages(const std::vector<PhScriptPackage> &packages) {
  auto *server = PhEngine::getInstance().findSubsystem<PhSettingsServer>();
  PhTypeInfo *type = PhTypeRegistry::getType<PhRustPackageSettings>();
  if (!server ||
      !server->setValue(
          type, "packages",
          PhVariant(std::make_shared<std::vector<PhScriptPackage>>(packages))))
    return false;
  if (PhEngine::getInstance().getProject())
    server->saveScope(PhSettingsScope::Project);
  return true;
}

bool PhRustPackages::upToDate(const PhScriptPackageJob &job) {
  if (job.packages.empty())
    return true;
  const std::string root = job.project.string();
  const PhRustProject project(_cargo, root, PhRustProject::buildRootOf(root),
                              _crateDir);
  // Nothing to fetch with, so nothing that waits for a yes.
  if (!project.canBuild())
    return true;
  if (job.resolve)
    return false;
  const std::string lockText = readText(project.lockPath());
  return !lockText.empty() &&
         project.fetchedText() ==
             PhRustProject::fetchedTextOf(job.packages, lockText);
}

PhScriptPackageStatus PhRustPackages::sync(const PhScriptPackageJob &job,
                                           std::stop_token stop,
                                           const Progress &progress) {
  PhScriptPackageStatus status;
  const std::string root = job.project.string();
  PhRustProject project(_cargo, root, PhRustProject::buildRootOf(root),
                        _crateDir);
  const std::string before = project.fetchedText();

  if (job.packages.empty()) {
    // The lock stays: it also pins the plugin's own crates, and the next
    // build drops what nothing depends on any more.
    if (!before.empty()) {
      project.clearFetched();
      rebuildScripts();
    }
    status.diagnostic = PhDiagnostic::ok("No packages");
    return status;
  }
  // Where nothing can fetch -- an export -- the crates are the ones the
  // project's build was made with.
  if (!project.canBuild()) {
    const std::string prebuilt = project.prebuiltPackagesText();
    if (PhRustProject::packagesOfRecord(prebuilt) != job.packages)
      return failed("There is no cargo here to fetch the crates with, and "
                    "the project's build was made with others",
                    {});
    const size_t split = prebuilt.find("\n\n");
    status.locked = lockedOf(prebuilt.starts_with('\n') ? prebuilt.substr(1)
                             : split == std::string::npos
                                 ? std::string()
                                 : prebuilt.substr(split + 2));
    status.diagnostic = PhDiagnostic::ok("Built into the project's build");
    return status;
  }
  if (const std::string bad = invalidOf(job.packages); !bad.empty())
    return failed("'" + bad + "' is not a crate cargo takes", {});

  std::string lockText = readText(project.lockPath());
  if (!job.resolve && !lockText.empty() &&
      before == PhRustProject::fetchedTextOf(job.packages, lockText)) {
    status.locked = lockedOf(lockText);
    status.diagnostic = PhDiagnostic::ok("Installed");
    return status;
  }

  // fetch keeps what the lock pins and adds what it lacks; update works the
  // versions out again.
  progress(job.resolve ? PhScriptPackageState::Resolving
                       : PhScriptPackageState::Installing,
           job.resolve ? "Working out versions" : "Fetching");
  const PhRustProject::ToolResult fetched =
      project.fetch(job.packages, job.resolve, stop);
  if (fetched.stopped)
    return status;
  if (fetched.code != 0)
    return failed("cargo could not fetch the crates", fetched.output);
  // update only rewrites the lock; the crates it names come with fetch.
  if (job.resolve) {
    progress(PhScriptPackageState::Installing, "Fetching");
    const PhRustProject::ToolResult again =
        project.fetch(job.packages, false, stop);
    if (again.stopped)
      return status;
    if (again.code != 0)
      return failed("cargo could not fetch the crates", again.output);
  }

  lockText = readText(project.lockPath());
  if (!project.setFetched(job.packages, lockText))
    return failed("Cannot write into " + PhRustProject::buildRootOf(root), {});
  status.locked = lockedOf(lockText);
  rebuildScripts();
  PH_LOG_INFO("Rust: the project's crates are fetched ({} with dependencies)",
              status.locked.size());
  status.diagnostic = PhDiagnostic::ok("Installed");
  return status;
}

std::vector<std::string> PhRustPackages::versions(const std::string &name,
                                                  std::string &error) {
  if (!isName(name)) {
    error = "'" + name + "' is not a crate name";
    return {};
  }
  // crates.io's sparse index: a line of JSON for every version, oldest first.
  PhHttpClient client("https://index.crates.io");
  client.setDefaultHeader("User-Agent", "PhantomStudio");
  client.setConnectionTimeout(10);
  client.setReadTimeout(20);
  const PhHttpClient::Response response = client.get(indexPathOf(name));
  if (response.status == 404) {
    error = "crates.io has no crate named " + name;
    return {};
  }
  if (!response.ok()) {
    error = response.status
                ? "crates.io answered " + std::to_string(response.status)
                : "crates.io did not answer: " + response.error;
    return {};
  }
  std::vector<std::string> out;
  std::istringstream lines(response.body);
  for (std::string line; std::getline(lines, line);) {
    bool ok = false;
    const PhArchive entry = PhArchive::fromJson(line, &ok);
    if (ok && !entry.value("yanked", false))
      out.push_back(entry.value("vers", ""));
  }
  std::ranges::reverse(out);
  return out;
}

PH_REGISTRATION {
  PhType<PhRustPackageSettings>("RustPackageSettings")
      .module("Rust")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "Project")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Scripting")
      .type_meta(PhMeta::Description,
                 "The crates the project's Rust scripts depend on.")
      .property("packages", &PhRustPackageSettings::packages)
      .meta("label", std::string("Rust Crates"))
      .meta(PhMeta::Description,
            std::string("Crates from crates.io for the project's Rust "
                        "scripts. cargo locks them into Cargo.lock at the "
                        "project root -- commit it -- and builds them into "
                        "the scripts' library. A source is a git URL or a "
                        "path in the project; features are the crate's"));
}
