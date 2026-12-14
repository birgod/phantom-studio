#include "PhCSharpPackages.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <os/PhAtomicFile.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scripting/PhScriptDomain.hpp>
#include <scripting/PhScriptPackageServer.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <serialization/PhArchive.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhCSharpProject.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <map>

namespace fs = std::filesystem;

namespace {

PhCSharpPackages *gCurrent = nullptr;

std::string readText(const fs::path &path) {
  PhFile file(PhFilePath::toUtf8(path));
  return file.open(PhFile::ReadOnly | PhFile::Text) ? file.readAll()
                                                    : std::string();
}

bool isControl(char c) { return static_cast<unsigned char>(c) < 0x20; }

// A NuGet id; also what keeps one from being read as an option of dotnet's.
bool isName(const std::string &text) {
  return !text.empty() &&
         (std::isalnum(static_cast<unsigned char>(text[0])) ||
          text[0] == '_') &&
         std::ranges::all_of(text, [](char c) {
           return std::isalnum(static_cast<unsigned char>(c)) || c == '.' ||
                  c == '_' || c == '-';
         });
}

// The first package dotnet must not be given, or empty. A ';' would split an
// MSBuild list; a tab or a newline the restored record.
std::string invalidOf(const std::vector<PhScriptPackage> &packages) {
  for (const auto &package : packages) {
    const bool versionOk =
        !package.version.starts_with('-') &&
        std::ranges::all_of(package.version, [](char c) {
          return std::isalnum(static_cast<unsigned char>(c)) ||
                 std::string_view(".-+*,[]() ").find(c) !=
                     std::string_view::npos;
        });
    const bool sourceOk = !package.source.starts_with('-') &&
                          std::ranges::none_of(package.source, [](char c) {
                            return c == ';' || isControl(c);
                          });
    if (!isName(package.name) || !versionOk || !sourceOk)
      return package.name.empty() ? std::string("(no name)") : package.name;
  }
  return {};
}

// Name -> resolved version, every package the lock holds.
std::map<std::string, std::string> lockedOf(const std::string &lockText) {
  std::map<std::string, std::string> out;
  if (lockText.empty())
    return out;
  const PhArchive lock = PhArchive::parse(lockText, PhArchive::Format::JSON);
  if (const PhArchive *frameworks = lock.find("dependencies"))
    for (const auto &[framework, packages] : frameworks->members())
      for (const auto &[name, entry] : packages.members())
        out.emplace(name, entry.value("resolved", ""));
  return out;
}

// The lock part of a restored record (PhCSharpProject::restoredTextOf).
std::string lockOfRecord(const std::string &record) {
  if (record.starts_with('\n'))
    return record.substr(1);
  const size_t split = record.find("\n\n");
  return split == std::string::npos ? std::string() : record.substr(split + 2);
}

fs::path nugetCache() {
  if (const char *set = std::getenv("NUGET_PACKAGES"); set && *set)
    return PhFilePath::fromUtf8(set);
#ifdef _WIN32
  const char *home = std::getenv("USERPROFILE");
#else
  const char *home = std::getenv("HOME");
#endif
  return home ? PhFilePath::fromUtf8(home) / ".nuget" / "packages" : fs::path();
}

std::string lowered(std::string text) {
  std::ranges::transform(text, text.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return text;
}

bool hasNativeCode(const fs::path &cache, const std::string &name,
                   const std::string &version) {
  std::error_code error;
  const fs::path runtimes =
      cache / lowered(name) / lowered(version) / "runtimes";
  for (const auto &rid : fs::directory_iterator(runtimes, error))
    if (fs::exists(rid.path() / "native", error))
      return true;
  return false;
}

// Scripts reference what was just restored once they build again.
void rebuildScripts() {
  PhEngine::getInstance().post([] {
    auto *scripting =
        PhEngine::getInstance().findSubsystem<PhScriptingServer>();
    if (!scripting || !scripting->hasLanguage("csharp"))
      return;
    if (auto domain = scripting->domain("csharp"))
      for (const std::string &moduleId : domain->moduleIds())
        scripting->queueReload(moduleId);
  });
}

PhScriptPackageStatus failed(std::string message, std::string output) {
  PhScriptPackageStatus status;
  status.state = PhScriptPackageState::Failed;
  status.diagnostic = PhDiagnostic::error(std::move(message));
  status.output = std::move(output);
  PH_LOG_ERROR("DotNet: {}\n{}", status.diagnostic.message, status.output);
  return status;
}

// A source naming one of the project's indexes is no feed of its own: NuGet
// looks in every source of nuget.config.
std::vector<PhScriptPackage> forNuGet(std::vector<PhScriptPackage> packages,
                                      const PhScriptPackageIndexes &indexes) {
  for (auto &package : packages)
    if (indexes.find(package.source))
      package.source.clear();
  return packages;
}

constexpr std::string_view kGenerated =
    "<!-- Generated by Phantom Studio from CSharpPackageSettings.indexes. Do "
    "not edit. -->";

std::string xmlAttribute(const std::string &text) {
  std::string out;
  for (char c : text) {
    switch (c) {
    case '&':
      out += "&amp;";
      break;
    case '<':
      out += "&lt;";
      break;
    case '>':
      out += "&gt;";
      break;
    case '"':
      out += "&quot;";
      break;
    default:
      out += c;
    }
  }
  return out;
}

std::vector<PhScriptPackageVersion>
versionsOf(const std::map<std::string, std::string> &locked) {
  std::vector<PhScriptPackageVersion> out;
  for (const auto &[name, version] : locked)
    out.push_back({name, version});
  return out;
}

} // namespace

void PhCSharpPackageSettings::applied() {
  auto *packages = PhCSharpPackages::current();
  if (!packages)
    return;
  if (auto *server =
          PhEngine::getInstance().findSubsystem<PhScriptPackageServer>())
    server->sync(packages->language());
}

PhCSharpPackages::PhCSharpPackages(std::string dotnet)
    : _dotnet(std::move(dotnet)) {
  gCurrent = this;
}

PhCSharpPackages::~PhCSharpPackages() {
  if (gCurrent == this)
    gCurrent = nullptr;
}

PhCSharpPackages *PhCSharpPackages::current() { return gCurrent; }

std::string
PhCSharpPackages::writeNuGetConfig(const std::string &projectRoot,
                                   const PhScriptPackageIndexes &indexes) {
  const fs::path path = PhFilePath::fromUtf8(projectRoot) / "nuget.config";
  const std::string existing = readText(path);
  const bool ours = existing.find(kGenerated) != std::string::npos;
  std::error_code error;
  if (indexes.list.empty()) {
    // One of the person's own is theirs to keep.
    if (ours)
      fs::remove(path, error);
    return {};
  }
  if (!existing.empty() && !ours)
    return "The project's nuget.config is not Phantom's: move it away, and "
           "list its sources as the C# package indexes";
  const bool replaces =
      std::ranges::any_of(indexes.list, &PhScriptPackageIndex::replacesDefault);
  std::string text = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n" +
                     std::string(kGenerated) +
                     "\n<configuration>\n  <packageSources>\n";
  // nuget.org, and the machine's own sources, are inherited unless one of
  // ours stands in for them.
  if (replaces)
    text += "    <clear />\n";
  for (const auto &index : indexes.list) {
    text += "    <add key=\"" + xmlAttribute(index.name) + "\" value=\"" +
            xmlAttribute(index.url) + "\" protocolVersion=\"3\"";
    // NuGet refuses plain http unless told; the person chose it.
    if (index.url.starts_with("http://"))
      text += " allowInsecureConnections=\"true\"";
    text += " />\n";
  }
  text += "  </packageSources>\n</configuration>\n";
  if (text != existing &&
      !phWriteFileAtomically(PhFilePath::toUtf8(path), text))
    return "Cannot write " + PhFilePath::toUtf8(path);
  return {};
}

std::vector<std::pair<std::string, std::string>>
PhCSharpPackages::environmentOf(const PhScriptPackageIndexes &indexes) {
  std::vector<std::pair<std::string, std::string>> out;
  for (const auto &[name, secret] : indexes.secrets) {
    auto [user, password] = PhScriptPackageIndexes::userOf(secret);
    // A token alone: NuGet still wants a user, and the feeds that take a
    // token do not look at it.
    if (password.empty())
      password = std::exchange(user, "token");
    out.emplace_back("NuGetPackageSourceCredentials_" + name,
                     "Username=" + user + ";Password=" + password);
  }
  return out;
}

std::vector<PhScriptPackageIndex> PhCSharpPackages::indexes() const {
  const auto *settings = PhSettingsServer::section<PhCSharpPackageSettings>();
  return settings ? settings->indexes : std::vector<PhScriptPackageIndex>{};
}

std::vector<PhScriptPackage> PhCSharpPackages::packages() const {
  const auto *settings = PhSettingsServer::section<PhCSharpPackageSettings>();
  return settings ? settings->packages : std::vector<PhScriptPackage>{};
}

bool PhCSharpPackages::setPackages(
    const std::vector<PhScriptPackage> &packages) {
  auto *server = PhEngine::getInstance().findSubsystem<PhSettingsServer>();
  PhTypeInfo *type = PhTypeRegistry::getType<PhCSharpPackageSettings>();
  if (!server ||
      !server->setValue(
          type, "packages",
          PhVariant(std::make_shared<std::vector<PhScriptPackage>>(packages))))
    return false;
  if (PhEngine::getInstance().getProject())
    server->saveScope(PhSettingsScope::Project);
  return true;
}

bool PhCSharpPackages::upToDate(const PhScriptPackageJob &job) {
  if (job.packages.empty())
    return true;
  const std::string root = PhFilePath::toUtf8(job.project);
  const PhCSharpProject project(_dotnet, root,
                                PhCSharpProject::buildRootOf(root));
  // Nothing to fetch with, so nothing that waits for a yes.
  if (!project.canBuild())
    return true;
  if (job.resolve)
    return false;
  const std::string lockText =
      readText(PhFilePath::fromUtf8(project.lockPath()));
  return !lockText.empty() &&
         project.restoredText() ==
             PhCSharpProject::restoredTextOf(
                 forNuGet(job.packages, job.indexes), lockText);
}

PhScriptPackageStatus PhCSharpPackages::sync(const PhScriptPackageJob &job,
                                             std::stop_token stop,
                                             const Progress &progress) {
  PhScriptPackageStatus status;
  const std::string root = PhFilePath::toUtf8(job.project);
  PhCSharpProject project(_dotnet, root, PhCSharpProject::buildRootOf(root));
  const fs::path lockPath = PhFilePath::fromUtf8(project.lockPath());
  const std::string before = project.restoredText();
  const std::vector<PhScriptPackage> packages =
      forNuGet(job.packages, job.indexes);
  std::error_code error;
  // Even with no packages: versions() looks a name up in these sources.
  if (project.canBuild())
    if (const std::string bad = writeNuGetConfig(root, job.indexes);
        !bad.empty())
      return failed(bad, {});

  if (job.packages.empty()) {
    if (!before.empty()) {
      project.clearRestored();
      rebuildScripts();
    }
    // Locks only PhantomScripts.csproj, which is generated.
    fs::remove(lockPath, error);
    status.diagnostic = PhDiagnostic::ok("No packages");
    return status;
  }
  // Where nothing can restore -- an export -- the packages are the ones the
  // project's build came with.
  if (!project.canBuild()) {
    const std::string prebuilt = project.prebuiltPackagesText();
    if (PhCSharpProject::packagesOfRecord(prebuilt) != packages)
      return failed("There is no .NET SDK here to restore the packages with, "
                    "and the project's build was made with others",
                    {});
    status.locked = versionsOf(lockedOf(lockOfRecord(prebuilt)));
    status.diagnostic = PhDiagnostic::ok("Installed with the project's build");
    return status;
  }
  if (const std::string bad = invalidOf(job.packages); !bad.empty())
    return failed("'" + bad + "' is not a package NuGet takes", {});

  std::string lockText = readText(lockPath);
  if (!job.resolve && !lockText.empty() &&
      before == PhCSharpProject::restoredTextOf(packages, lockText)) {
    status.locked = versionsOf(lockedOf(lockText));
    status.diagnostic = PhDiagnostic::ok("Installed");
    return status;
  }

  // The lock answers unless it is missing, asked to be worked out again, or
  // made for another list (NU1004), which only a relock can tell.
  if (const std::string problem = job.indexes.problem(); !problem.empty())
    return failed(problem, {});
  bool relock = job.resolve || lockText.empty();
  progress(relock ? PhScriptPackageState::Resolving
                  : PhScriptPackageState::Installing,
           relock ? "Working out versions" : "Installing");
  const auto environment = environmentOf(job.indexes);
  PhCSharpProject::ToolResult restored =
      project.restore(packages, relock, stop, environment);
  if (!relock && !restored.stopped && restored.code != 0 &&
      restored.output.find("NU1004") != std::string::npos) {
    relock = true;
    progress(PhScriptPackageState::Resolving, "Working out versions");
    restored = project.restore(packages, true, stop, environment);
  }
  if (restored.stopped)
    return status;
  if (restored.code != 0)
    return failed("dotnet could not restore the packages",
                  job.indexes.redacted(restored.output));

  lockText = readText(lockPath);
  if (!project.setRestored(packages, lockText))
    return failed("Cannot write into " + PhCSharpProject::buildRootOf(root),
                  {});
  const auto locked = lockedOf(lockText);
  status.locked = versionsOf(locked);
  rebuildScripts();

  // A native library cannot be unloaded: one that a version before brought
  // in is still the one in the process.
  const fs::path cache = nugetCache();
  for (const auto &[name, version] : lockedOf(lockOfRecord(before))) {
    const auto now = locked.find(name);
    if ((now == locked.end() || now->second != version) &&
        hasNativeCode(cache, name, version)) {
      status.state = PhScriptPackageState::RestartNeeded;
      status.diagnostic = PhDiagnostic::warning(
          "Installed: " + name +
          " has native code, so the new version is used once the program "
          "starts again");
      return status;
    }
  }
  PH_LOG_INFO("DotNet: the project's packages are restored ({} with "
              "dependencies)",
              locked.size());
  status.diagnostic = PhDiagnostic::ok("Installed");
  return status;
}

std::vector<std::string>
PhCSharpPackages::versions(const std::string &name,
                           const PhScriptPackageIndexes &indexes,
                           std::string &error) {
  if (_dotnet.empty()) {
    error = "There is no dotnet CLI to ask NuGet with";
    return {};
  }
  if (!isName(name)) {
    error = "'" + name + "' is not a package NuGet takes";
    return {};
  }
  if (error = indexes.problem(); !error.empty())
    return {};
  // The sources of nuget.config: the project's (written by the last sync),
  // then the machine's, nuget.org unless one says otherwise.
  const PhCSharpProject::ToolResult search = PhCSharpProject::run(
      _dotnet, {"package", "search", name, "--exact-match", "--format", "json"},
      std::stop_token(), 0, environmentOf(indexes),
      PhFilePath::toUtf8(PhFilePath::projectRoot()));
  const size_t start = search.output.find('{');
  if (search.code != 0 || start == std::string::npos) {
    error = indexes.redacted(search.output);
    return {};
  }
  const PhArchive answer =
      PhArchive::parse(search.output.substr(start), PhArchive::Format::JSON);
  std::vector<std::string> out;
  if (const PhArchive *results = answer.find("searchResult"))
    for (const PhArchive &source : results->elements())
      if (const PhArchive *packages = source.find("packages"))
        for (const PhArchive &package : packages->elements()) {
          const std::string version = package.value("version", "");
          if (!version.empty() && std::ranges::find(out, version) == out.end())
            out.push_back(version);
        }
  // Oldest first, as NuGet lists them.
  std::ranges::reverse(out);
  if (out.empty())
    error = "NuGet has no package named " + name;
  return out;
}

PH_REGISTRATION {
  PhType<PhCSharpPackageSettings>("CSharpPackageSettings")
      .module("DotNet")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "Project")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Scripting")
      .type_meta(PhMeta::Description,
                 "The NuGet packages the project's C# scripts use.")
      .property("packages", &PhCSharpPackageSettings::packages)
      .meta("label", std::string("C# Packages"))
      .meta(PhMeta::Description,
            std::string("Packages from NuGet for the project's C# scripts. "
                        "dotnet locks them into packages.lock.json at the "
                        "project root -- commit it -- and the build copies "
                        "them beside the scripts' assembly. A source is a "
                        "feed (a folder or a URL) to look in besides "
                        "nuget.org"))
      .property("indexes", &PhCSharpPackageSettings::indexes)
      .meta("label", std::string("C# Package Indexes"))
      .meta(PhMeta::Description,
            std::string("The project's own NuGet feeds (a company's), "
                        "written as nuget.config at the project root, "
                        "searched for every package. To keep nuget.org and "
                        "the machine's feeds out, one replaces the "
                        "default"));
}
