#include "PhPythonPackages.hpp"

#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>
#include <os/PhProcess.hpp>
#include <plugin/PhPluginManifest.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhPythonBindings.hpp"
#include "PhPythonSettings.hpp"

#include <chrono>
#include <deque>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <stop_token>
#include <thread>
#include <utility>

namespace fs = std::filesystem;

namespace {

// Marks a folder as ours: only a folder holding it is ever deleted.
constexpr const char *kStamp = ".phantom-packages";

struct Wanted {
  fs::path folder;
  std::vector<std::string> requirements;
};

struct State {
  std::mutex mutex;
  fs::path python;
  bool started = false;
  // On sys.path now.
  std::string added;
  // What the next install is to make, while one runs.
  std::optional<Wanted> next;
  bool busy = false;
  std::jthread worker;
};

State &state() {
  static State instance;
  return instance;
}

std::string readStamp(const fs::path &folder) {
  std::ifstream in(folder / kStamp, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

bool writeStamp(const fs::path &folder, const std::string &stamp) {
  std::ofstream out(folder / kStamp, std::ios::binary | std::ios::trunc);
  out << stamp;
  return static_cast<bool>(out);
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
  State &s = state();
  const std::string path = PhFilePath::toUtf8(folder);
  std::string old;
  {
    std::lock_guard lock(s.mutex);
    if (s.added == path && !refresh)
      return;
    old = std::exchange(s.added, path);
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

bool install(const fs::path &python, const Wanted &wanted,
             std::stop_token stop) {
  const fs::path staging = wanted.folder.string() + ".installing";
  std::error_code error;
  fs::remove_all(staging, error);
  fs::create_directories(staging, error);
  if (error) {
    PH_LOG_ERROR("Python: cannot make {}: {}", PhFilePath::toUtf8(staging),
                 error.message());
    return false;
  }

  // -I: the user's PYTHONPATH and site-packages must not decide what is
  // installed. Binary wheels only: building from source runs the package's
  // own build code and needs a compiler this machine may not have.
  std::vector<std::string> args = {"-I",
                                   "-m",
                                   "pip",
                                   "install",
                                   "--disable-pip-version-check",
                                   "--no-input",
                                   "--only-binary=:all:",
                                   "--target",
                                   PhFilePath::toUtf8(staging)};
  args.insert(args.end(), wanted.requirements.begin(),
              wanted.requirements.end());

  PH_LOG_INFO("Python: installing the project's packages: {}", [&] {
    std::string list;
    for (const auto &r : wanted.requirements)
      list += (list.empty() ? "" : ", ") + r;
    return list;
  }());

  PhProcess pip;
  pip.setProcessGroup(true);
  if (!pip.start(PhFilePath::toUtf8(python), args)) {
    PH_LOG_ERROR("Python: cannot run {}", PhFilePath::toUtf8(python));
    return false;
  }
  // pip says why it failed at the end.
  std::deque<std::string> tail;
  std::string line;
  while (true) {
    if (stop.stop_requested()) {
      pip.terminate();
      pip.wait();
      fs::remove_all(staging, error);
      return false;
    }
    if (pip.readLineFor(line, std::chrono::milliseconds(200))) {
      tail.push_back(line);
      if (tail.size() > 20)
        tail.pop_front();
    } else if (!pip.isRunning()) {
      break;
    }
  }
  while (pip.readLineFor(line, std::chrono::milliseconds(0)))
    tail.push_back(line);
  const int code = pip.wait();
  if (code != 0) {
    std::string output;
    for (const auto &l : tail)
      output += "\n  " + l;
    PH_LOG_ERROR("Python: pip could not install the project's packages "
                 "(exit {}):{}",
                 code, output);
    fs::remove_all(staging, error);
    return false;
  }

  // Their console scripts name this machine's interpreter by its full path.
  fs::remove_all(staging / "bin", error);
  fs::remove_all(staging / "Scripts", error);
  if (!writeStamp(staging, PhPythonPackages::stampOf(wanted.requirements))) {
    fs::remove_all(staging, error);
    return false;
  }
  if (!swapIn(staging, wanted.folder)) {
    PH_LOG_WARN("Python: the project's packages are installed and take the "
                "place of the old ones when Python next starts");
    return false;
  }
  PH_LOG_INFO("Python: the project's packages are installed in {}",
              PhFilePath::toUtf8(wanted.folder));
  return true;
}

// What needs no pip: no packages, or the folder already installed for these.
// True when that is so and done.
bool settle(const Wanted &wanted) {
  if (wanted.folder.empty() || wanted.requirements.empty()) {
    putOnPath({});
    if (!wanted.folder.empty())
      removeOurs(wanted.folder);
    return true;
  }

  const std::string stamp = PhPythonPackages::stampOf(wanted.requirements);
  const fs::path staging = wanted.folder.string() + ".installing";
  std::error_code error;
  // An install that could not take the folder's place last time can now,
  // before Python has loaded anything from the old one.
  const bool swapped = fs::exists(staging / kStamp, error) &&
                       readStamp(staging) == stamp &&
                       swapIn(staging, wanted.folder);

  if (fs::exists(wanted.folder / kStamp, error) &&
      readStamp(wanted.folder) == stamp) {
    putOnPath(wanted.folder, swapped);
    return true;
  }
  return false;
}

void run(std::stop_token stop, Wanted wanted) {
  State &s = state();
  fs::path python;
  {
    std::lock_guard lock(s.mutex);
    python = s.python;
  }
  while (!stop.stop_requested()) {
    if (!settle(wanted) && install(python, wanted, stop))
      putOnPath(wanted.folder, true);
    std::lock_guard lock(s.mutex);
    if (!s.next) {
      s.busy = false;
      return;
    }
    wanted = std::move(*s.next);
    s.next.reset();
  }
  std::lock_guard lock(s.mutex);
  s.busy = false;
}

} // namespace

fs::path PhPythonPackages::folderOf(const fs::path &project) {
  return project / ".phantom" / "python" / PhPluginManifest::platformTag();
}

std::string
PhPythonPackages::stampOf(const std::vector<std::string> &requirements) {
  // The version too: packages built for one Python do not load in another.
  std::string stamp = "python " PH_PYTHON_VERSION "\n";
  for (const auto &requirement : requirements)
    stamp += requirement + "\n";
  return stamp;
}

void PhPythonPackages::start(fs::path python) {
  State &s = state();
  std::lock_guard lock(s.mutex);
  s.python = std::move(python);
  s.started = true;
}

void PhPythonPackages::stop() {
  State &s = state();
  std::jthread worker;
  {
    std::lock_guard lock(s.mutex);
    s.started = false;
    s.next.reset();
    worker = std::move(s.worker);
  }
  worker = {};
  std::lock_guard lock(s.mutex);
  s.added.clear();
  s.busy = false;
}

void PhPythonPackages::sync() {
  State &s = state();
  {
    std::lock_guard lock(s.mutex);
    if (!s.started)
      return;
  }

  const fs::path project = PhFilePath::projectRoot();
  const auto *settings = PhSettingsServer::section<PhPythonPackageSettings>();
  Wanted wanted{project.empty() ? fs::path() : folderOf(project), {}};
  if (settings) {
    for (const auto &requirement : settings->packages) {
      // A name and its version, never an option: a project must not point
      // pip at another index or a file outside it.
      if (requirement.empty())
        continue;
      if (requirement.front() == '-') {
        PH_LOG_ERROR("Python: '{}' is not a package; options are not passed "
                     "to pip",
                     requirement);
        continue;
      }
      wanted.requirements.push_back(requirement);
    }
  }

  // Behind an install under way, or its swap would undo this.
  {
    std::lock_guard lock(s.mutex);
    if (s.busy) {
      s.next = std::move(wanted);
      return;
    }
  }
  if (settle(wanted))
    return;

  std::lock_guard lock(s.mutex);
  if (s.python.empty()) {
    PH_LOG_ERROR("Python: the project's packages cannot be installed: this "
                 "Python has no executable to run pip with");
    return;
  }
  s.busy = true;
  s.worker = std::jthread(run, std::move(wanted));
}
