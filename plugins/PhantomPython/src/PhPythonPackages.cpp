#include "PhPythonPackages.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <os/PhAtomicFile.hpp>
#include <os/PhFilePath.hpp>
#include <os/PhProcess.hpp>
#include <plugin/PhPluginManifest.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <serialization/PhArchive.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhPythonBindings.hpp"
#include "PhPythonSettings.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <utility>

namespace fs = std::filesystem;

namespace {

// Marks a folder as ours: only a folder holding it is ever deleted. It holds
// the lock it was installed from, so an unchanged lock installs nothing.
constexpr const char *kStamp = ".phantom-packages";

PhPythonPackages *gCurrent = nullptr;

std::mutex gPathMutex;
// On sys.path now.
std::string gAdded;

std::string readText(const fs::path &path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

// A folder that is not ours -- the user's own, under the same name -- is
// left alone.
bool removeOurs(const fs::path &folder) {
  std::error_code error;
  if (!fs::exists(folder, error))
    return true;
  if (!fs::exists(folder / kStamp, error)) {
    PH_LOG_ERROR("Python: {} was not made by Phantom, so its packages are "
                 "not replaced; move it away",
                 PhFilePath::toUtf8(folder));
    return false;
  }
  fs::remove_all(folder, error);
  return !error;
}

// `refresh`: the folder's contents were replaced, so even the same path is
// put back, for Python to look at it again.
void putOnPath(const fs::path &folder, bool refresh = false) {
  const std::string path = folder.empty() ? "" : PhFilePath::toUtf8(folder);
  std::string old;
  {
    std::lock_guard lock(gPathMutex);
    if (gAdded == path && !refresh)
      return;
    old = std::exchange(gAdded, path);
  }
  if (!old.empty())
    PhPythonBindings::removeSitePackages({old});
  if (!path.empty())
    PhPythonBindings::addSitePackages({path});
}

// A staging folder installed whole takes the folder's place. False when the
// old one is held: on Windows a loaded extension module cannot be deleted
// until the process ends.
bool swapIn(const fs::path &staging, const fs::path &folder) {
  if (!removeOurs(folder))
    return false;
  std::error_code error;
  fs::rename(staging, folder, error);
  return !error;
}

std::set<std::string> distributionsIn(const fs::path &folder) {
  std::set<std::string> found;
  std::error_code error;
  for (const auto &entry : fs::directory_iterator(folder, error))
    if (entry.path().extension() == ".dist-info")
      found.insert(PhFilePath::toUtf8(entry.path().filename()));
  return found;
}

PhArchive parseLock(const std::string &text) {
  return PhArchive::parse(text, PhArchive::Format::TOML);
}

// The requirements the lock was made for, as written into its [tool.phantom]
// table; empty when it is not one of ours or not of this Python.
std::vector<std::string> lockedFor(const PhArchive &lock) {
  const PhArchive *tool = lock.find("tool");
  const PhArchive *ours = tool ? tool->find("phantom") : nullptr;
  if (!ours || ours->value("python", "") != PH_PYTHON_VERSION)
    return {};
  std::vector<std::string> out;
  if (const PhArchive *list = ours->find("requirements"))
    for (const PhArchive &entry : list->elements())
      out.push_back(entry.asString());
  return out;
}

std::vector<PhScriptPackageVersion> lockedVersions(const PhArchive &lock) {
  std::vector<PhScriptPackageVersion> out;
  if (const PhArchive *list = lock.find("packages"))
    for (const PhArchive &entry : list->elements())
      out.push_back({entry.value("name", ""), entry.value("version", "")});
  return out;
}

std::string tomlString(const std::string &text) {
  std::string out = "\"";
  for (char c : text) {
    if (c == '"' || c == '\\')
      out += '\\';
    out += c;
  }
  return out + "\"";
}

// What PyPI allows in a name (PEP 508); also what keeps a name from being
// read as one of pip's options.
bool isName(const std::string &text) {
  return !text.empty() && std::isalnum(static_cast<unsigned char>(text[0])) &&
         std::ranges::all_of(text, [](char c) {
           return std::isalnum(static_cast<unsigned char>(c)) || c == '.' ||
                  c == '_' || c == '-';
         });
}

// The first package pip must not be given, or empty.
std::string invalidOf(const std::vector<PhScriptPackage> &packages) {
  for (const auto &package : packages) {
    if (!isName(package.name) ||
        !std::ranges::all_of(package.features, isName) ||
        package.version.starts_with('-') || package.source.starts_with('-'))
      return package.name.empty() ? std::string("(no name)") : package.name;
  }
  return {};
}

std::vector<std::string>
requirementsOf(const std::vector<PhScriptPackage> &packages,
               const fs::path &project,
               const std::vector<PhScriptPackageIndex> &indexes) {
  std::vector<std::string> out;
  for (const auto &package : packages)
    if (!package.name.empty())
      out.push_back(PhPythonPackages::requirementOf(package, project, indexes));
  return out;
}

// The lock is committed: what pip wrote of an index's URL goes in without the
// secret, and pip finds it again by the host when it installs.
std::string withoutSecrets(std::string text,
                           const PhScriptPackageIndexes &indexes) {
  for (const auto &index : indexes.list) {
    const std::string with = indexes.urlWithSecret(index);
    const size_t scheme = index.url.find("://");
    if (with == index.url || scheme == std::string::npos)
      continue;
    // "://user:password@"
    const std::string userinfo =
        with.substr(scheme, with.size() - index.url.size() + 3);
    for (size_t at = text.find(userinfo); at != std::string::npos;
         at = text.find(userinfo, at))
      text.replace(at, userinfo.size(), "://");
  }
  return text;
}

struct PipResult {
  int code = -1;
  std::string output; // its last lines
  bool stopped = false;
};

PipResult runPip(const fs::path &python, const std::string &command,
                 const std::vector<std::string> &arguments,
                 const PhScriptPackageIndexes &indexes, std::stop_token stop) {
  // -I: the user's PYTHONPATH and site-packages must not decide what is
  // installed.
  std::vector<std::string> args = {
      "-I", "-m", "pip", command, "--disable-pip-version-check", "--no-input"};
  args.insert(args.end(), arguments.begin(), arguments.end());
  PipResult result;
  PhProcess pip;
  pip.setProcessGroup(true);
  if (!pip.start(PhFilePath::toUtf8(python), args,
                 PhPythonPackages::environmentOf(indexes))) {
    result.output = "cannot run " + PhFilePath::toUtf8(python);
    return result;
  }
  std::deque<std::string> tail;
  std::string line;
  const auto keep = [&](std::string text) {
    tail.push_back(std::move(text));
    if (tail.size() > 30)
      tail.pop_front();
  };
  while (true) {
    if (stop.stop_requested()) {
      pip.terminate();
      pip.wait();
      result.stopped = true;
      return result;
    }
    if (pip.readLineFor(line, std::chrono::milliseconds(200)))
      keep(line);
    else if (!pip.isRunning())
      break;
  }
  while (pip.readLineFor(line, std::chrono::milliseconds(0)))
    keep(line);
  result.code = pip.wait();
  for (const auto &l : tail)
    result.output += l + "\n";
  result.output = indexes.redacted(std::move(result.output));
  return result;
}

PhScriptPackageStatus failed(std::string message, std::string output) {
  PhScriptPackageStatus status;
  status.state = PhScriptPackageState::Failed;
  status.diagnostic = PhDiagnostic::error(std::move(message));
  status.output = std::move(output);
  PH_LOG_ERROR("Python: {}\n{}", status.diagnostic.message, status.output);
  return status;
}

} // namespace

PhPythonPackages::PhPythonPackages(fs::path python)
    : _python(std::move(python)) {
  gCurrent = this;
}

PhPythonPackages::~PhPythonPackages() {
  if (gCurrent == this)
    gCurrent = nullptr;
  std::lock_guard lock(gPathMutex);
  gAdded.clear();
}

PhPythonPackages *PhPythonPackages::current() { return gCurrent; }

fs::path PhPythonPackages::folderOf(const fs::path &project) {
  return project / ".phantom" / "python" / PhPluginManifest::platformTag();
}

fs::path PhPythonPackages::lockOf(const fs::path &project) {
  return project / ("pylock." + PhPluginManifest::platformTag() + ".toml");
}

std::string PhPythonPackages::requirementOf(
    const PhScriptPackage &package, const fs::path &project,
    const std::vector<PhScriptPackageIndex> &indexes) {
  std::string out = package.name;
  if (!package.features.empty()) {
    out += "[";
    for (size_t i = 0; i < package.features.size(); ++i)
      out += (i ? "," : "") + package.features[i];
    out += "]";
  }
  const bool fromAnIndex =
      std::ranges::find(indexes, package.source, &PhScriptPackageIndex::name) !=
      indexes.end();
  if (!package.source.empty() && !fromAnIndex) {
    std::string url = package.source;
    // A path names a file in the project: pip wants it as a URL.
    if (url.find("://") == std::string::npos) {
      fs::path path = PhFilePath::fromUtf8(url);
      if (path.is_relative())
        path = project / path;
      url = path.generic_string();
      url = "file://" + std::string(url.starts_with('/') ? "" : "/") + url;
    }
    return out + " @ " + url;
  }
  const std::string &version = package.version;
  // A bare version means that one, the way the other languages read it.
  if (!version.empty() && std::isdigit(static_cast<unsigned char>(version[0])))
    return out + "==" + version;
  return out + version;
}

std::vector<std::pair<std::string, std::string>>
PhPythonPackages::environmentOf(const PhScriptPackageIndexes &indexes) {
  if (indexes.list.empty())
    return {};
  std::string primary;
  std::string extra;
  for (const auto &index : indexes.list) {
    const std::string url = indexes.urlWithSecret(index);
    if (index.replacesDefault && primary.empty())
      primary = url;
    else
      extra += (extra.empty() ? "" : " ") + url;
  }
  std::vector<std::pair<std::string, std::string>> out = {
      {"PIP_INDEX_URL", primary.empty() ? "https://pypi.org/simple" : primary}};
  if (!extra.empty())
    out.emplace_back("PIP_EXTRA_INDEX_URL", extra);
  return out;
}

std::vector<PhScriptPackageIndex> PhPythonPackages::indexes() const {
  const auto *settings = PhSettingsServer::section<PhPythonPackageSettings>();
  return settings ? settings->indexes : std::vector<PhScriptPackageIndex>{};
}

std::vector<PhScriptPackage> PhPythonPackages::packages() const {
  const auto *settings = PhSettingsServer::section<PhPythonPackageSettings>();
  return settings ? settings->packages : std::vector<PhScriptPackage>{};
}

bool PhPythonPackages::setPackages(
    const std::vector<PhScriptPackage> &packages) {
  auto *server = PhEngine::getInstance().findSubsystem<PhSettingsServer>();
  PhTypeInfo *type = PhTypeRegistry::getType<PhPythonPackageSettings>();
  if (!server ||
      !server->setValue(
          type, "packages",
          PhVariant(std::make_shared<std::vector<PhScriptPackage>>(packages))))
    return false;
  // Kept, as an edit in the settings panel is.
  if (PhEngine::getInstance().getProject())
    server->saveScope(PhSettingsScope::Project);
  return true;
}

bool PhPythonPackages::upToDate(const PhScriptPackageJob &job) {
  const auto requirements =
      requirementsOf(job.packages, job.project, job.indexes.list);
  // Taking packages away fetches nothing.
  if (requirements.empty())
    return true;
  if (job.resolve)
    return false;
  const std::string lockText = readText(lockOf(job.project));
  return !lockText.empty() && lockedFor(parseLock(lockText)) == requirements &&
         readText(folderOf(job.project) / kStamp) == lockText;
}

void PhPythonPackages::settle() {
  const fs::path project = PhFilePath::projectRoot();
  const auto requirements = requirementsOf(packages(), project, indexes());
  if (requirements.empty()) {
    putOnPath({});
    return;
  }
  const fs::path folder = folderOf(project);
  const std::string lockText = readText(lockOf(project));
  if (lockText.empty() || lockedFor(parseLock(lockText)) != requirements)
    return;
  // An install that could not take the folder's place last time can now,
  // before Python has loaded anything from the old one.
  const fs::path staging = folder.string() + ".installing";
  const bool swapped =
      readText(staging / kStamp) == lockText && swapIn(staging, folder);
  if (readText(folder / kStamp) == lockText)
    putOnPath(folder, swapped);
}

PhScriptPackageStatus PhPythonPackages::sync(const PhScriptPackageJob &job,
                                             std::stop_token stop,
                                             const Progress &progress) {
  PhScriptPackageStatus status;
  const fs::path folder = folderOf(job.project);
  const fs::path lockPath = lockOf(job.project);
  const auto requirements =
      requirementsOf(job.packages, job.project, job.indexes.list);
  std::error_code error;

  if (requirements.empty()) {
    putOnPath({});
    removeOurs(folder);
    // Only a lock of ours: one written by hand is the person's.
    if (!lockedFor(parseLock(readText(lockPath))).empty())
      fs::remove(lockPath, error);
    status.diagnostic = PhDiagnostic::ok("No packages");
    return status;
  }
  if (_python.empty())
    return failed("This Python has no executable to run pip with", {});
  if (const std::string bad = invalidOf(job.packages); !bad.empty())
    return failed("'" + bad + "' is not a package name pip takes", {});
  if (const std::string problem = job.indexes.problem(); !problem.empty())
    return failed(problem, {});

  // The lock: written again when the list changed, or when asked to.
  std::string lockText = readText(lockPath);
  if (job.resolve || lockText.empty() ||
      lockedFor(parseLock(lockText)) != requirements) {
    progress(PhScriptPackageState::Resolving, "Working out versions");
    const fs::path written = lockPath.string() + ".writing";
    // Binary wheels only: building from source runs the package's own build
    // code and needs a compiler this machine may not have.
    std::vector<std::string> args = {"--only-binary=:all:", "-o",
                                     PhFilePath::toUtf8(written)};
    args.insert(args.end(), requirements.begin(), requirements.end());
    const PipResult pip = runPip(_python, "lock", args, job.indexes, stop);
    if (pip.stopped || pip.code != 0) {
      fs::remove(written, error);
      return pip.stopped
                 ? status
                 : failed("pip could not work out the versions", pip.output);
    }
    // What it was made for, so that the next look knows it still answers.
    std::string tool =
        "\n[tool.phantom]\npython = " + tomlString(PH_PYTHON_VERSION) +
        "\nrequirements = [";
    for (size_t i = 0; i < requirements.size(); ++i)
      tool += (i ? ", " : "") + tomlString(requirements[i]);
    tool += "]\n";
    lockText = withoutSecrets(readText(written), job.indexes) + tool;
    fs::remove(written, error);
    if (job.indexes.redacted(lockText) != lockText)
      return failed("pip wrote a secret into the lock, so it is not kept", {});
    if (!phWriteFileAtomically(PhFilePath::toUtf8(lockPath), lockText))
      return failed("Cannot write " + PhFilePath::toUtf8(lockPath), {});
  }
  status.locked = lockedVersions(parseLock(lockText));

  if (readText(folder / kStamp) == lockText) {
    putOnPath(folder);
    status.diagnostic = PhDiagnostic::ok("Installed");
    return status;
  }

  progress(PhScriptPackageState::Installing, "Installing");
  const fs::path staging = folder.string() + ".installing";
  fs::remove_all(staging, error);
  fs::create_directories(staging, error);
  if (error)
    return failed("Cannot make " + PhFilePath::toUtf8(staging),
                  error.message());
  // The lock names every package, so no dependency is looked for again.
  const PipResult pip =
      runPip(_python, "install",
             {"--no-deps", "--only-binary=:all:", "--target",
              PhFilePath::toUtf8(staging), "-r", PhFilePath::toUtf8(lockPath)},
             job.indexes, stop);
  if (pip.stopped || pip.code != 0) {
    fs::remove_all(staging, error);
    return pip.stopped
               ? status
               : failed("pip could not install the packages", pip.output);
  }
  // Their console scripts name this machine's interpreter by its full path.
  fs::remove_all(staging / "bin", error);
  fs::remove_all(staging / "Scripts", error);
  if (!phWriteFileAtomically(PhFilePath::toUtf8(staging / kStamp), lockText))
    return failed("Cannot write into " + PhFilePath::toUtf8(staging), {});

  // A version scripts already imported stays in memory -- Python cannot let
  // go of an extension module -- and a package half old and half new is
  // worse, so a replaced one waits for the next start (settle() swaps it in).
  const auto before = distributionsIn(folder);
  const auto after = distributionsIn(staging);
  const bool replaced = std::ranges::any_of(
      before, [&](const std::string &d) { return !after.contains(d); });
  if ((replaced &&
       PhPythonBindings::importedFrom(PhFilePath::toUtf8(folder))) ||
      !swapIn(staging, folder)) {
    status.state = PhScriptPackageState::RestartNeeded;
    status.diagnostic = PhDiagnostic::warning(
        "Installed: the new versions are used once the program starts again");
    return status;
  }
  putOnPath(folder, true);
  PH_LOG_INFO("Python: the project's packages are installed in {}",
              PhFilePath::toUtf8(folder));
  status.diagnostic = PhDiagnostic::ok("Installed");
  return status;
}

std::vector<std::string>
PhPythonPackages::versions(const std::string &name,
                           const PhScriptPackageIndexes &indexes,
                           std::string &error) {
  if (_python.empty()) {
    error = "This Python has no executable to run pip with";
    return {};
  }
  if (error = indexes.problem(); !error.empty())
    return {};
  const PipResult pip = runPip(_python, "index", {"versions", "--json", name},
                               indexes, std::stop_token());
  const auto start = pip.output.find('{');
  if (pip.code != 0 || start == std::string::npos) {
    error = pip.output;
    return {};
  }
  const PhArchive answer =
      PhArchive::parse(pip.output.substr(start), PhArchive::Format::JSON);
  std::vector<std::string> out;
  if (const PhArchive *list = answer.find("versions"))
    for (const PhArchive &entry : list->elements())
      out.push_back(entry.asString());
  return out;
}
