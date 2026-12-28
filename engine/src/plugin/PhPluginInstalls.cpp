#include "plugin/PhPluginInstalls.hpp"

#include "PhEngine.hpp"
#include "core/PhActivity.hpp"
#include "core/PhCallerStop.hpp"
#include "os/PhFilePath.hpp"
#include "plugin/PhPluginCatalog.hpp"
#include "plugin/PhPluginManifest.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <filesystem>
#include <format>
#include <stop_token>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr int kLongestWaitMs = 30000;

// The file, or none with why in `error`. Only the network and the file.
fs::path download(const std::string &id, const std::string &index,
                  const std::stop_token &stop,
                  const std::function<void(int64_t, int64_t)> &progress,
                  std::string &error) {
  const PhPluginCatalog catalog = phFetchPluginCatalog(index, stop);
  if (stop.stop_requested()) {
    error = "stopped";
    return {};
  }
  const auto offer = std::ranges::find(catalog.plugins, id, &PhPluginOffer::id);
  if (!catalog.succeeded) {
    error = catalog.message;
    return {};
  }
  if (offer == catalog.plugins.end()) {
    error = std::format("{} offers no {} for {}", catalog.url, id,
                        PhPluginManifest::platformTag());
    return {};
  }
  if (!catalog.sameBuild) {
    error = catalog.message;
    return {};
  }
  PhActivity activity("Downloading " + offer->name);
  // Not where a window's own downloads go: the same plugin may be on its way
  // there.
  return phDownloadPluginOffer(
      *offer, PhFilePath::resolve("cache://plugins/downloads/asked"), error,
      [&](int64_t received, int64_t total) {
        if (total > 0)
          activity.setPart(static_cast<double>(received) /
                           static_cast<double>(total));
        progress(received, total);
        return true;
      },
      stop);
}

PhPluginInstall installed(const PhPluginInstalls::Install &install,
                          const std::string &id, const fs::path &file) {
  PhPluginInstall result;
  try {
    result = install(PhFilePath::toUtf8(file));
  } catch (const std::exception &e) {
    result.id = id;
    result.message = e.what();
  }
  std::error_code ignored;
  fs::remove(file, ignored);
  return result;
}

} // namespace

class PhPluginInstalls::Fetch : public std::enable_shared_from_this<Fetch> {
public:
  Fetch(std::string id, std::string index, Install install)
      : _id(std::move(id)), _index(std::move(index)),
        _install(std::move(install)) {
    _result.id = _id;
    _result.downloading = true;
  }
  ~Fetch() { stop(); }

  void start() {
    _worker = std::jthread([this] { run(); });
  }
  void stop() { _stop.request_stop(); }

  // False when it is not over yet.
  bool wait(std::chrono::milliseconds longest) {
    const auto end = std::chrono::steady_clock::now() + longest;
    const std::stop_token gone = PhCallerStop::token();
    std::unique_lock lock(_mutex);
    // Now and then it is seen whether anybody still asks, and whether there is
    // an engine to install it.
    while (_result.downloading && std::chrono::steady_clock::now() < end &&
           !_stop.stop_requested() && !gone.stop_requested() &&
           PhEngine::instance().state() == PhEngineState::Running)
      _changed.wait_for(lock, std::min<std::chrono::steady_clock::duration>(
                                  end - std::chrono::steady_clock::now(),
                                  std::chrono::milliseconds(100)));
    return !_result.downloading;
  }
  PhPluginInstall result() const {
    const std::lock_guard lock(_mutex);
    PhPluginInstall result = _result;
    if (result.downloading)
      result.message = _stop.stop_requested()
                           ? "stopped"
                           : "it is on its way: ask again to wait for it";
    result.downloading = result.downloading && !_stop.stop_requested();
    return result;
  }

private:
  void run() {
    std::string error;
    fs::path file;
    try {
      file = download(
          _id, _index, _stop.get_token(),
          [this](int64_t received, int64_t total) {
            const std::lock_guard lock(_mutex);
            _result.received = received;
            _result.total = total;
          },
          error);
    } catch (const std::exception &e) {
      error = e.what();
    }
    if (file.empty()) {
      PhPluginInstall failed;
      failed.id = _id;
      failed.message = error;
      return finish(std::move(failed));
    }
    PhEngine::instance().post([weak = weak_from_this(), file] {
      const auto self = weak.lock();
      if (!self || self->_stop.stop_requested()) {
        std::error_code ignored;
        fs::remove(file, ignored);
        return;
      }
      self->finish(installed(self->_install, self->_id, file));
    });
  }
  void finish(PhPluginInstall result) {
    {
      const std::lock_guard lock(_mutex);
      result.received = _result.received;
      result.total = _result.total;
      _result = std::move(result);
    }
    _changed.notify_all();
  }

  const std::string _id;
  const std::string _index;
  const Install _install;
  std::stop_source _stop;
  mutable std::mutex _mutex;
  std::condition_variable _changed;
  PhPluginInstall _result;
  // Declared last: joined first, while what it uses is there.
  std::jthread _worker;
};

PhPluginInstalls::PhPluginInstalls(Install install, std::string index)
    : _install(std::move(install)), _index(std::move(index)),
      _engineThread(std::this_thread::get_id()) {}

PhPluginInstalls::~PhPluginInstalls() { stopAll(); }

PhPluginInstall PhPluginInstalls::install(const std::string &id, int waitMs) {
  if (std::this_thread::get_id() == _engineThread) {
    // One that is on its way already is let go: it would come second.
    stop(id);
    PhPluginInstall result;
    result.id = id;
    const fs::path file = download(
        id, _index, PhCallerStop::token(),
        [&](int64_t received, int64_t total) {
          result.received = received;
          result.total = total;
        },
        result.message);
    if (file.empty())
      return result;
    PhPluginInstall done = installed(_install, id, file);
    done.received = result.received;
    done.total = result.total;
    return done;
  }

  std::shared_ptr<Fetch> fetch;
  {
    const std::lock_guard lock(_mutex);
    auto &there = _fetches[id];
    if (!there) {
      there = std::make_shared<Fetch>(id, _index, _install);
      there->start();
    }
    fetch = there;
    ++_waiting;
  }
  const bool isOver = fetch->wait(
      std::chrono::milliseconds(std::clamp(waitMs, 0, kLongestWaitMs)));
  PhPluginInstall result = fetch->result();
  {
    const std::lock_guard lock(_mutex);
    // Told now: asked for again, it is installed again.
    if (const auto it = _fetches.find(id);
        isOver && it != _fetches.end() && it->second == fetch)
      _fetches.erase(it);
  }
  // Its thread ends with the last who holds it, before this counts as gone.
  fetch.reset();
  const std::lock_guard lock(_mutex);
  // Under the lock: once it is let go, this may be gone too.
  --_waiting;
  _left.notify_all();
  return result;
}

bool PhPluginInstalls::stop(const std::string &id) {
  std::shared_ptr<Fetch> fetch;
  {
    const std::lock_guard lock(_mutex);
    const auto it = _fetches.find(id);
    if (it == _fetches.end())
      return false;
    fetch = std::move(it->second);
    _fetches.erase(it);
  }
  fetch->stop();
  return true;
}

void PhPluginInstalls::stopAll() {
  decltype(_fetches) all;
  {
    const std::lock_guard lock(_mutex);
    all.swap(_fetches);
  }
  for (const auto &[id, fetch] : all)
    fetch->stop();
  std::unique_lock lock(_mutex);
  _left.wait(lock, [this] { return _waiting == 0; });
}
