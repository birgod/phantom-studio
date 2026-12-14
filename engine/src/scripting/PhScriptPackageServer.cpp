#include "scripting/PhScriptPackageServer.hpp"

#include "PhEngine.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhCredentialSettings.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <condition_variable>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>

namespace {

struct Entry {
  std::shared_ptr<PhScriptPackageBackend> backend;
  PhScriptPackageStatus status;
  std::optional<PhScriptPackageJob> pending;
  // Held back until approve().
  std::optional<PhScriptPackageJob> held;
  bool running = false;
  std::stop_source stop;
  // As the last request read them, for versions(), which runs on any thread
  // and so cannot read the settings itself.
  PhScriptPackageIndexes indexes;
};

// Main thread: the settings, and the secrets in them, are read there.
PhScriptPackageIndexes indexesOf(const PhScriptPackageBackend &backend) {
  PhScriptPackageIndexes out{backend.indexes(), {}};
  for (const auto &index : out.list)
    if (const auto secret = phSecret(index.credential))
      out.secrets[index.name] = *secret;
  return out;
}

// On the main thread, where the editor and scripts listen. Looked up again
// there: the server may be gone by the time the task runs.
void announce(const std::string &language) {
  PhEngine::getInstance().post([language] {
    if (auto *server =
            PhEngine::getInstance().findSubsystem<PhScriptPackageServer>())
      server->changed().notify({language});
  });
}

} // namespace

struct PhScriptPackageServer::Impl {
  mutable std::mutex mutex;
  std::condition_variable_any wake;
  std::map<std::string, Entry> entries;
  PhSignal<PhScriptPackagesChangedEvent> changed;
  bool approvalRequired = false;
  std::filesystem::path approvedProject;
  std::jthread worker;
  PhSignal<PhSettingsChangedEvent>::ConnectionId settingsConnection = 0;

  // Main thread. A secret given after the project opened reaches the next
  // look-up of versions without a sync.
  void refreshIndexes() {
    std::vector<std::shared_ptr<PhScriptPackageBackend>> backends;
    {
      std::lock_guard lock(mutex);
      for (const auto &[language, entry] : entries)
        backends.push_back(entry.backend);
    }
    for (const auto &backend : backends) {
      auto indexes = indexesOf(*backend);
      std::lock_guard lock(mutex);
      if (auto it = entries.find(backend->language()); it != entries.end())
        it->second.indexes = std::move(indexes);
    }
  }

  void run(std::stop_token stop) {
    std::unique_lock lock(mutex);
    while (true) {
      auto next = entries.end();
      wake.wait(lock, stop, [&] {
        next = std::ranges::find_if(entries, [](const auto &e) {
          return e.second.pending.has_value();
        });
        return next != entries.end();
      });
      if (stop.stop_requested())
        return;

      const std::string language = next->first;
      Entry &entry = next->second;
      PhScriptPackageJob job = std::move(*entry.pending);
      entry.pending.reset();
      entry.running = true;
      entry.stop = std::stop_source();
      std::stop_token jobStop = entry.stop.get_token();
      auto backend = entry.backend;
      const bool gated = approvalRequired && approvedProject != job.project;
      lock.unlock();

      // Asked only when it matters: whether there is anything to fetch.
      if (gated && !backend->upToDate(job)) {
        backend.reset();
        lock.lock();
        auto it = entries.find(language);
        if (it != entries.end()) {
          it->second.running = false;
          if (!it->second.pending) {
            const size_t count = job.packages.size();
            it->second.held = std::move(job);
            it->second.status.state = PhScriptPackageState::WaitingForApproval;
            it->second.status.diagnostic = PhDiagnostic::warning(
                std::format("This project installs {} package{}: approve to "
                            "download and install them",
                            count, count == 1 ? "" : "s"));
          }
        }
        wake.notify_all();
        lock.unlock();
        announce(language);
        lock.lock();
        continue;
      }

      const auto progress = [this, language](PhScriptPackageState state,
                                             const std::string &message) {
        {
          std::lock_guard guard(mutex);
          auto it = entries.find(language);
          if (it == entries.end())
            return;
          it->second.status.state = state;
          it->second.status.diagnostic = PhDiagnostic::info(message);
        }
        announce(language);
      };
      PhScriptPackageStatus status = backend->sync(job, jobStop, progress);
      // Before running is cleared: removeBackend() returns once it is, and the
      // backend's code goes with its plugin.
      backend.reset();

      lock.lock();
      auto it = entries.find(language);
      if (it != entries.end()) {
        it->second.running = false;
        if (!jobStop.stop_requested())
          it->second.status = std::move(status);
      }
      wake.notify_all();
      lock.unlock();
      announce(language);
      lock.lock();
    }
  }

  void request(const std::string &language, bool resolve) {
    std::shared_ptr<PhScriptPackageBackend> backend;
    {
      std::lock_guard lock(mutex);
      auto it = entries.find(language);
      if (it == entries.end())
        return;
      backend = it->second.backend;
    }
    PhScriptPackageJob job{PhFilePath::projectRoot(), backend->packages(),
                           resolve, indexesOf(*backend)};
    {
      std::lock_guard lock(mutex);
      auto it = entries.find(language);
      if (it == entries.end())
        return;
      it->second.indexes = job.indexes;
      // A job already waiting is replaced, but a resolve asked of it stays.
      if (it->second.pending)
        job.resolve = job.resolve || it->second.pending->resolve;
      if (it->second.held)
        job.resolve = job.resolve || it->second.held->resolve;
      it->second.held.reset();
      it->second.pending = std::move(job);
    }
    wake.notify_all();
  }

  std::shared_ptr<PhScriptPackageBackend>
  backendOf(const std::string &language) const {
    std::lock_guard lock(mutex);
    auto it = entries.find(language);
    return it == entries.end() ? nullptr : it->second.backend;
  }
};

PhScriptPackageServer::PhScriptPackageServer()
    : _impl(std::make_unique<Impl>()) {}

PhScriptPackageServer::~PhScriptPackageServer() { finalize(); }

bool PhScriptPackageServer::initialize() {
  if (auto *settings =
          PhEngine::getInstance().findSubsystem<PhSettingsServer>())
    _impl->settingsConnection = settings->changed().connect(
        [impl = _impl.get()](const PhSettingsChangedEvent &) {
          impl->refreshIndexes();
        });
  _impl->worker = std::jthread(
      [impl = _impl.get()](std::stop_token stop) { impl->run(stop); });
  return true;
}

void PhScriptPackageServer::finalize() {
  if (_impl->settingsConnection != 0) {
    if (auto *settings =
            PhEngine::getInstance().findSubsystem<PhSettingsServer>())
      settings->changed().disconnect(_impl->settingsConnection);
    _impl->settingsConnection = 0;
  }
  {
    std::lock_guard lock(_impl->mutex);
    for (auto &[language, entry] : _impl->entries) {
      entry.pending.reset();
      entry.stop.request_stop();
    }
  }
  if (_impl->worker.joinable()) {
    _impl->worker.request_stop();
    _impl->worker.join();
  }
  std::lock_guard lock(_impl->mutex);
  _impl->entries.clear();
}

void PhScriptPackageServer::addBackend(
    std::shared_ptr<PhScriptPackageBackend> backend) {
  if (!backend)
    return;
  const std::string language = backend->language();
  auto indexes = indexesOf(*backend);
  {
    std::lock_guard lock(_impl->mutex);
    auto &entry = _impl->entries[language];
    entry.backend = std::move(backend);
    entry.indexes = std::move(indexes);
  }
  announce(language);
}

void PhScriptPackageServer::removeBackend(const std::string &language) {
  {
    std::unique_lock lock(_impl->mutex);
    auto it = _impl->entries.find(language);
    if (it == _impl->entries.end())
      return;
    it->second.pending.reset();
    it->second.stop.request_stop();
    _impl->wake.wait(lock, [&] {
      auto at = _impl->entries.find(language);
      return at == _impl->entries.end() || !at->second.running;
    });
    _impl->entries.erase(language);
  }
  announce(language);
}

std::vector<std::string> PhScriptPackageServer::languages() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<std::string> out;
  for (const auto &[language, entry] : _impl->entries)
    out.push_back(language);
  return out;
}

std::vector<PhScriptPackage>
PhScriptPackageServer::packages(const std::string &language) const {
  auto backend = _impl->backendOf(language);
  return backend ? backend->packages() : std::vector<PhScriptPackage>{};
}

bool PhScriptPackageServer::add(const std::string &language,
                                const std::string &name,
                                const std::string &version) {
  auto backend = _impl->backendOf(language);
  if (!backend || name.empty())
    return false;
  auto list = backend->packages();
  auto it = std::ranges::find(list, name, &PhScriptPackage::name);
  if (it != list.end())
    it->version = version;
  else
    list.push_back({.name = name, .version = version});
  return backend->setPackages(list);
}

bool PhScriptPackageServer::remove(const std::string &language,
                                   const std::string &name) {
  auto backend = _impl->backendOf(language);
  if (!backend)
    return false;
  auto list = backend->packages();
  const auto removed = std::ranges::remove(list, name, &PhScriptPackage::name);
  if (removed.empty())
    return false;
  list.erase(removed.begin(), removed.end());
  return backend->setPackages(list);
}

bool PhScriptPackageServer::update(const std::string &language) {
  if (!_impl->backendOf(language))
    return false;
  _impl->request(language, true);
  return true;
}

PhScriptPackageStatus
PhScriptPackageServer::status(const std::string &language) const {
  std::lock_guard lock(_impl->mutex);
  auto it = _impl->entries.find(language);
  return it == _impl->entries.end() ? PhScriptPackageStatus{}
                                    : it->second.status;
}

std::vector<std::string>
PhScriptPackageServer::versions(const std::string &language,
                                const std::string &name) {
  std::shared_ptr<PhScriptPackageBackend> backend;
  PhScriptPackageIndexes indexes;
  {
    std::lock_guard lock(_impl->mutex);
    auto it = _impl->entries.find(language);
    if (it == _impl->entries.end())
      return {};
    backend = it->second.backend;
    indexes = it->second.indexes;
  }
  std::string error;
  return backend->versions(name, indexes, error);
}

void PhScriptPackageServer::sync(const std::string &language) {
  _impl->request(language, false);
}

bool PhScriptPackageServer::busy() const {
  std::lock_guard lock(_impl->mutex);
  return std::ranges::any_of(_impl->entries, [](const auto &e) {
    return e.second.running || e.second.pending.has_value();
  });
}

void PhScriptPackageServer::setApprovalRequired(bool required) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->approvalRequired = required;
    if (required)
      return;
    for (auto &[language, entry] : _impl->entries)
      if (entry.held && !entry.pending)
        entry.pending = std::exchange(entry.held, std::nullopt);
  }
  _impl->wake.notify_all();
}

void PhScriptPackageServer::approve() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->approvedProject = PhFilePath::projectRoot();
    for (auto &[language, entry] : _impl->entries)
      if (entry.held) {
        if (!entry.pending)
          entry.pending = std::move(entry.held);
        entry.held.reset();
      }
  }
  _impl->wake.notify_all();
}

bool PhScriptPackageServer::approved() const {
  std::lock_guard lock(_impl->mutex);
  return !_impl->approvalRequired ||
         _impl->approvedProject == PhFilePath::projectRoot();
}

PhSignal<PhScriptPackagesChangedEvent> &PhScriptPackageServer::changed() {
  return _impl->changed;
}

PH_REGISTRATION {
  PhType<PhScriptPackage>("ScriptPackage")
      .module("Scripting")
      .constructor<>()
      .type_meta(PhMeta::Description,
                 "A library the project's scripts use, from the language's "
                 "package index")
      .property("name", &PhScriptPackage::name)
      .meta(PhMeta::Description,
            "As the index knows it: numpy, Newtonsoft.Json, serde")
      .property("version", &PhScriptPackage::version)
      .meta(PhMeta::Description,
            "A range in the language's own spelling (>=2,<3; 13.*; 1.0). "
            "Empty: the newest when it is first locked")
      .property("features", &PhScriptPackage::features)
      .meta(PhMeta::Description, "Rust's features, Python's extras")
      .property("source", &PhScriptPackage::source)
      .meta(PhMeta::Description,
            "Empty: the language's index. Otherwise the name of one of the "
            "project's indexes, a git URL or a path in the project");

  PhType<PhScriptPackageIndex>("ScriptPackageIndex")
      .module("Scripting")
      .constructor<>()
      .type_meta(PhMeta::Description,
                 "A package index of the project's own, a company's: beside "
                 "the language's, or in its place")
      .property("name", &PhScriptPackageIndex::name)
      .meta(PhMeta::Description,
            "How a package's source names it. Letters, digits, - and _")
      .property("url", &PhScriptPackageIndex::url)
      .meta(PhMeta::Description,
            "Python: a simple index (https://host/simple). C#: a NuGet v3 "
            "feed (https://host/v3/index.json). Rust: a registry index "
            "(sparse+https://host/index/)")
      .property("credential", &PhScriptPackageIndex::credential)
      .meta(PhMeta::Description,
            "The name of this machine's secret it takes (Credentials, "
            "--secret): user:password, or a token. Empty: none")
      .property("replacesDefault", &PhScriptPackageIndex::replacesDefault)
      .meta(PhMeta::Description,
            "Only this index, not PyPI / nuget.org / crates.io: a mirror of "
            "it. Keeps a public package of the same name from being taken "
            "for the company's");

  PhType<PhScriptPackageVersion>("ScriptPackageVersion")
      .module("Scripting")
      .constructor<>()
      .type_meta(PhMeta::Description, "A package as the lock file has it")
      .property("name", &PhScriptPackageVersion::name)
      .meta(PhMeta::Description, "As the index knows it")
      .property("version", &PhScriptPackageVersion::version)
      .meta(PhMeta::Description, "The exact version installed");

  PhEnum<PhScriptPackageState>("ScriptPackageState")
      .module("Scripting")
      .value("Ready", PhScriptPackageState::Ready)
      .value("Resolving", PhScriptPackageState::Resolving)
      .value("Installing", PhScriptPackageState::Installing)
      .value("Failed", PhScriptPackageState::Failed)
      .value("RestartNeeded", PhScriptPackageState::RestartNeeded)
      .value("WaitingForApproval", PhScriptPackageState::WaitingForApproval);

  PhType<PhScriptPackageStatus>("ScriptPackageStatus")
      .module("Scripting")
      .constructor<>()
      .type_meta(PhMeta::Description,
                 "How a language's packages are doing in the open project")
      .property("state", &PhScriptPackageStatus::state)
      .meta(PhMeta::Description,
            "Ready, Resolving (writing the lock), Installing, Failed, "
            "RestartNeeded (installed, used once the program starts again) "
            "or WaitingForApproval (approve to download and install)")
      .property("diagnostic", &PhScriptPackageStatus::diagnostic)
      .meta(PhMeta::Description, "What it is doing, or why it failed")
      .property("locked", &PhScriptPackageStatus::locked)
      .meta(PhMeta::Description,
            "What the lock settled on, dependencies included")
      .property("output", &PhScriptPackageStatus::output)
      .meta(PhMeta::Description, "The end of what the tool said, on failure");

  PhType<PhScriptPackagesChangedEvent>("ScriptPackagesChangedEvent")
      .module("Scripting")
      .constructor<>()
      .property("language", &PhScriptPackagesChangedEvent::language)
      .meta(PhMeta::Description, "Whose packages or state changed");

  PhType<PhScriptPackageServer>("ScriptPackageServer")
      .module("Scripting")
      .base_class<PhSubsystem>()
      .type_meta(PhMeta::Description,
                 "The libraries the project's scripts use, for every "
                 "language: listed in the project's settings, locked in a "
                 "file beside it, installed by the language's own tool")
      .signal("changed", &PhScriptPackageServer::changed)
      .method("languages", &PhScriptPackageServer::languages)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description, "The languages that take packages")
      .method("packages", &PhScriptPackageServer::packages)
      .params({"language"})
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description, "What the project lists for a language")
      .method("add", &PhScriptPackageServer::add)
      .params({"language", "name", "version"})
      .meta(PhMeta::Description,
            "Lists a package, or changes the version range of one listed. "
            "Installed in the background; status says when")
      .method("remove", &PhScriptPackageServer::remove)
      .params({"language", "name"})
      .meta(PhMeta::Description, "Takes a package off the list")
      .method("update", &PhScriptPackageServer::update)
      .params({"language"})
      .meta(PhMeta::Description,
            "Works the versions out again within the ranges listed, and "
            "installs them")
      .method("status", &PhScriptPackageServer::status)
      .params({"language"})
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "Ready, working, failed or waiting for a restart, with what the "
            "lock settled on")
      .method("versions", &PhScriptPackageServer::versions)
      .params({"language", "name"})
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The versions the index offers for a package, newest first. "
            "Asks the network")
      .method("sync", &PhScriptPackageServer::sync)
      .params({"language"})
      .meta(PhMeta::Internal, true)
      .method("setApprovalRequired",
              &PhScriptPackageServer::setApprovalRequired)
      .params({"required"})
      .meta(PhMeta::Internal, true)
      .method("approve", &PhScriptPackageServer::approve)
      .meta(PhMeta::Description,
            "Lets the open project's packages be downloaded and installed. "
            "The editor asks for this the first time a project is opened")
      .method("approved", &PhScriptPackageServer::approved)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "Whether the open project's packages may be installed")
      .method("busy", &PhScriptPackageServer::busy)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description, "Whether a tool runs or waits to");
}
