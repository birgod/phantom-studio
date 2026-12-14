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

// "https://host/a/b/" -> "https://host", "/a/b".
std::pair<std::string, std::string> splitUrl(std::string url) {
  if (url.starts_with("sparse+"))
    url.erase(0, 7);
  while (url.ends_with('/'))
    url.pop_back();
  const size_t scheme = url.find("://");
  const size_t path = scheme == std::string::npos ? std::string::npos
                                                  : url.find('/', scheme + 3);
  if (path == std::string::npos)
    return {url, ""};
  return {url.substr(0, path), url.substr(path)};
}

} // namespace

std::vector<std::pair<std::string, std::string>>
PhRustPackages::environmentOf(const PhScriptPackageIndexes &indexes) {
  std::vector<std::pair<std::string, std::string>> out;
  for (const auto &[name, secret] : indexes.secrets) {
    std::string variable = "CARGO_REGISTRIES_";
    for (char c : name)
      variable +=
          c == '-'
              ? '_'
              : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    out.emplace_back(variable + "_TOKEN", secret);
  }
  return out;
}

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

std::vector<PhScriptPackageIndex> PhRustPackages::indexes() const {
  const auto *settings = PhSettingsServer::section<PhRustPackageSettings>();
  return settings ? settings->indexes : std::vector<PhScriptPackageIndex>{};
}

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
             PhRustProject::fetchedTextOf(
                 PhRustProject::withRegistries(job.packages, job.indexes),
                 lockText);
}

PhScriptPackageStatus PhRustPackages::sync(const PhScriptPackageJob &job,
                                           std::stop_token stop,
                                           const Progress &progress) {
  PhScriptPackageStatus status;
  const std::string root = job.project.string();
  PhRustProject project(_cargo, root, PhRustProject::buildRootOf(root),
                        _crateDir);
  const std::string before = project.fetchedText();
  const std::vector<PhScriptPackage> packages =
      PhRustProject::withRegistries(job.packages, job.indexes);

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
    if (PhRustProject::packagesOfRecord(prebuilt) != packages)
      return failed("There is no cargo here to fetch the crates with, and "
                    "the project's build was made with others",
                    {});
    const size_t split = prebuilt.find("\n\n");
    status.locked =
        lockedOf(prebuilt.starts_with('\n')   ? prebuilt.substr(1)
                 : split == std::string::npos ? std::string()
                                              : prebuilt.substr(split + 2));
    status.diagnostic = PhDiagnostic::ok("Built into the project's build");
    return status;
  }
  if (const std::string bad = invalidOf(job.packages); !bad.empty())
    return failed("'" + bad + "' is not a crate cargo takes", {});
  if (const std::string problem = job.indexes.problem(); !problem.empty())
    return failed(problem, {});
  if (!project.writeRegistries(job.indexes))
    return failed("Cannot write " + project.registriesPath(), {});

  std::string lockText = readText(project.lockPath());
  if (!job.resolve && !lockText.empty() &&
      before == PhRustProject::fetchedTextOf(packages, lockText)) {
    status.locked = lockedOf(lockText);
    status.diagnostic = PhDiagnostic::ok("Installed");
    return status;
  }

  // fetch keeps what the lock pins and adds what it lacks; update works the
  // versions out again.
  progress(job.resolve ? PhScriptPackageState::Resolving
                       : PhScriptPackageState::Installing,
           job.resolve ? "Working out versions" : "Fetching");
  const auto environment = environmentOf(job.indexes);
  const PhRustProject::ToolResult fetched =
      project.fetch(packages, job.resolve, stop, environment);
  if (fetched.stopped)
    return status;
  if (fetched.code != 0)
    return failed("cargo could not fetch the crates",
                  job.indexes.redacted(fetched.output));
  // update only rewrites the lock; the crates it names come with fetch.
  if (job.resolve) {
    progress(PhScriptPackageState::Installing, "Fetching");
    const PhRustProject::ToolResult again =
        project.fetch(packages, false, stop, environment);
    if (again.stopped)
      return status;
    if (again.code != 0)
      return failed("cargo could not fetch the crates",
                    job.indexes.redacted(again.output));
  }

  lockText = readText(project.lockPath());
  if (!project.setFetched(packages, lockText))
    return failed("Cannot write into " + PhRustProject::buildRootOf(root), {});
  status.locked = lockedOf(lockText);
  rebuildScripts();
  PH_LOG_INFO("Rust: the project's crates are fetched ({} with dependencies)",
              status.locked.size());
  status.diagnostic = PhDiagnostic::ok("Installed");
  return status;
}

std::vector<std::string>
PhRustPackages::versions(const std::string &name,
                         const PhScriptPackageIndexes &indexes,
                         std::string &error) {
  if (!isName(name)) {
    error = "'" + name + "' is not a crate name";
    return {};
  }
  if (error = indexes.problem(); !error.empty())
    return {};
  // Where to look, in order: a mirror in crates.io's place, or crates.io;
  // then the project's other registries. Only sparse ones can be asked.
  struct Registry {
    std::string label;
    std::string url;
    std::string token;
  };
  const auto tokenOf = [&indexes](const std::string &index) {
    const auto it = indexes.secrets.find(index);
    return it == indexes.secrets.end() ? std::string() : it->second;
  };
  const auto sparse = [](const std::string &url) {
    return url.starts_with("sparse+") || url.starts_with("http");
  };
  std::vector<Registry> registries;
  const auto mirror = std::ranges::find_if(
      indexes.list, &PhScriptPackageIndex::replacesDefault);
  if (mirror == indexes.list.end())
    registries.push_back({"crates.io", "https://index.crates.io", {}});
  else if (sparse(mirror->url))
    registries.push_back({mirror->name, mirror->url, tokenOf(mirror->name)});
  for (const auto &index : indexes.list)
    if (!index.replacesDefault && sparse(index.url))
      registries.push_back({index.name, index.url, tokenOf(index.name)});

  error.clear();
  for (const Registry &registry : registries) {
    const auto [base, prefix] = splitUrl(registry.url);
    // A sparse index: a line of JSON for every version, oldest first.
    PhHttpClient client(base);
    client.setDefaultHeader("User-Agent", "PhantomStudio");
    if (!registry.token.empty())
      client.setDefaultHeader("Authorization", registry.token);
    client.setConnectionTimeout(10);
    client.setReadTimeout(20);
    const PhHttpClient::Response response =
        client.get(prefix + indexPathOf(name));
    if (response.status == 404) {
      error += (error.empty() ? "" : "; ") + registry.label +
               " has no crate named " + name;
      continue;
    }
    if (!response.ok()) {
      error +=
          (error.empty() ? "" : "; ") +
          (response.status
               ? registry.label + " answered " + std::to_string(response.status)
               : registry.label + " did not answer: " + response.error);
      continue;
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
    error.clear();
    return out;
  }
  error = indexes.redacted(error);
  return {};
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
                        "the scripts' library. A source is one of the "
                        "indexes by name, a git URL or a path in the "
                        "project; features are the crate's"))
      .property("indexes", &PhRustPackageSettings::indexes)
      .meta("label", std::string("Rust Registries"))
      .meta(PhMeta::Description,
            std::string("The project's own registries (a company's sparse "
                        "index). A crate comes from one when its source "
                        "names it; one that replaces the default stands in "
                        "for crates.io, a mirror"));
}
