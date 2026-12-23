#include "PhBrowserHost.hpp"

#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>
#include <os/PhProcess.hpp>
#include <os/PhThread.hpp>
#include <plugin/PhPluginManifest.hpp>
#include <serialization/PhArchive.hpp>
#include "PhBrowserPage.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

using namespace std::chrono_literals;

namespace {

// How long the program stays when nothing shows a page: scenes that follow one
// another would otherwise start it over and over.
constexpr auto kIdle = 30s;
// How long it may take to say that it is there. A cold start reads 300 MB.
constexpr auto kStart = 60s;

} // namespace

struct PhBrowserHost::Impl {
  std::mutex mutex;
  std::condition_variable_any changed;
  std::map<int, std::shared_ptr<PhBrowserPage>> pages;
  int nextId = 1;
  // The program is there and has been told of the pages.
  bool ready = false;
  std::deque<std::string> lines; // for it, not yet written
  std::jthread thread;

  int idOf(const PhBrowserPage *page) const {
    for (const auto &[id, held] : pages)
      if (held.get() == page)
        return id;
    return 0;
  }

  void tellAll(const PhDiagnostic &why) {
    std::vector<std::shared_ptr<PhBrowserPage>> all;
    {
      std::lock_guard lock(mutex);
      for (const auto &[id, page] : pages)
        all.push_back(page);
    }
    for (const auto &page : all)
      page->waitFor(why);
  }

  // Tells the program of a page it does not know.
  void open(int id, const std::shared_ptr<PhBrowserPage> &page) {
    PhArchive opening = page->opening(id);
    if (opening.empty())
      return;
    std::lock_guard lock(mutex);
    if (ready && pages.contains(id))
      lines.push_back(opening.toJson());
    changed.notify_all();
  }

  void write(std::stop_token stop, PhProcess &process,
             std::atomic<bool> &done) {
    PhThread::setCurrentThreadName("PhBrowserWriter");
    const struct Last {
      std::atomic<bool> &done;
      ~Last() { done = true; }
    } last{done};
    while (!stop.stop_requested()) {
      std::string line;
      {
        std::unique_lock lock(mutex);
        if (!changed.wait(lock, stop, [this] { return !lines.empty(); }))
          return;
        line = std::move(lines.front());
        lines.pop_front();
      }
      if (!process.writeLine(line))
        return;
    }
  }

  void hear(const PhArchive &event) {
    std::shared_ptr<PhBrowserPage> page;
    {
      std::lock_guard lock(mutex);
      const auto found = pages.find(static_cast<int>(event["page"].asInt()));
      if (found != pages.end())
        page = found->second;
    }
    if (page)
      page->hear(event);
  }

  // Runs the program until it ends or is no longer needed. False when it could
  // not be used: `why` says so.
  bool runOnce(std::stop_token stop, std::string &why) {
    const std::string program = PhBrowserHost::program();
    std::error_code error;
    if (!std::filesystem::is_regular_file(PhFilePath::fromUtf8(program),
                                          error)) {
      why = "The plugin's browser program is missing: " + program;
      return false;
    }
    PhProcess process;
    process.setProcessGroup(true);
    if (!process.start(program, {"--ph-profile=" + PhFilePath::resolveString(
                                                       "local://browser")})) {
      why = "The browser program does not start: " + program;
      return false;
    }

    // Declared after the process, so it is over before the process is.
    std::atomic<bool> written{true};
    std::jthread writer;
    bool there = false;
    const auto started = std::chrono::steady_clock::now();
    std::optional<std::chrono::steady_clock::time_point> idleSince;
    while (!stop.stop_requested()) {
      std::string line;
      if (process.readLineFor(line, 100ms)) {
        bool parsed = false;
        const PhArchive event = PhArchive::fromJson(line, &parsed);
        if (!parsed || !event.isObject())
          continue;
        const std::string what = event.value("event", "");
        if (what == "unusable") {
          why = event.value("why", "The browser does not start.");
          break;
        }
        if (what != "ready") {
          hear(event);
          continue;
        }
        there = true;
        PH_LOG_INFO("PhantomBrowser: the browser is running");
        if (!event["sandbox"].asBool(true))
          PH_LOG_WARN("PhantomBrowser: this system does not let the browser "
                      "shut its pages in (user namespaces are restricted); "
                      "show only pages you trust");
        std::vector<std::pair<int, std::shared_ptr<PhBrowserPage>>> known;
        {
          std::lock_guard lock(mutex);
          ready = true;
          lines.clear();
          known.assign(pages.begin(), pages.end());
        }
        for (const auto &[id, page] : known)
          open(id, page);
        written = false;
        writer =
            std::jthread([this, &process, &written](std::stop_token token) {
              write(token, process, written);
            });
        continue;
      }
      if (!process.isRunning()) {
        why = there ? "The browser ended unexpectedly."
                    : "The browser program ended before it was ready.";
        break;
      }
      const auto now = std::chrono::steady_clock::now();
      if (!there && now - started > kStart) {
        why = "The browser does not answer.";
        break;
      }
      std::lock_guard lock(mutex);
      if (!pages.empty()) {
        idleSince.reset();
      } else if (!idleSince) {
        idleSince = now;
      } else if (now - *idleSince > kIdle) {
        ready = false;
        break;
      }
    }

    {
      std::lock_guard lock(mutex);
      ready = false;
      lines.clear();
    }
    if (writer.joinable()) {
      writer.request_stop();
      changed.notify_all();
    }
    // One that hangs may not even read what it is told.
    for (int i = 0; i < 50 && !written; ++i)
      std::this_thread::sleep_for(10ms);
    if (!written)
      process.terminate();
    if (writer.joinable())
      writer.join();
    // With its stdin closed it ends by itself, having written down what pages
    // have stored; what is left of it after that is ended.
    process.closeStdin();
    int code = 0;
    process.waitForFinished(3s, code);
    process.terminate();
    return why.empty();
  }

  void run(std::stop_token stop) {
    PhThread::setCurrentThreadName("PhBrowserHost");
    int failures = 0;
    while (!stop.stop_requested()) {
      {
        std::unique_lock lock(mutex);
        if (!changed.wait(lock, stop, [this] { return !pages.empty(); }))
          return;
      }
      tellAll(PhDiagnostic::info("Starting the browser."));
      std::string why;
      const auto started = std::chrono::steady_clock::now();
      if (runOnce(stop, why) || stop.stop_requested()) {
        failures = 0;
        continue;
      }
      // One that ran for a while and ended is started again at once.
      if (std::chrono::steady_clock::now() - started > 60s)
        failures = 0;
      PH_LOG_ERROR("PhantomBrowser: {}", why);
      tellAll(PhDiagnostic::error(why));
      const auto delay = std::chrono::seconds(1ll << std::min(failures++, 5));
      std::unique_lock lock(mutex);
      changed.wait_for(lock, stop, delay, [] { return false; });
    }
  }
};

PhBrowserHost::PhBrowserHost() : _impl(std::make_unique<Impl>()) {}
PhBrowserHost::~PhBrowserHost() { shutdown(); }

PhBrowserHost &PhBrowserHost::instance() {
  static PhBrowserHost host;
  return host;
}

std::string PhBrowserHost::program() {
  std::string path =
      "plugin://Browser/runtime/" + PhPluginManifest::platformTag() + "/";
#if defined(_WIN32)
  path += "PhBrowserHelper.exe";
#elif defined(__APPLE__)
  path += "PhBrowserHelper.app/Contents/MacOS/PhBrowserHelper";
#else
  path += "PhBrowserHelper";
#endif
  return PhFilePath::resolveString(path);
}

void PhBrowserHost::add(std::shared_ptr<PhBrowserPage> page) {
  int id = 0;
  bool ready = false;
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->idOf(page.get()))
      return;
    id = _impl->nextId++;
    _impl->pages[id] = page;
    ready = _impl->ready;
    if (!_impl->thread.joinable())
      _impl->thread =
          std::jthread([this](std::stop_token stop) { _impl->run(stop); });
  }
  _impl->changed.notify_all();
  if (ready)
    _impl->open(id, page);
}

void PhBrowserHost::remove(const PhBrowserPage *page) {
  tell(page, PhArchive::object({{"do", "close"}}));
  std::shared_ptr<PhBrowserPage> last; // let go of after the lock
  std::lock_guard lock(_impl->mutex);
  if (const int id = _impl->idOf(page)) {
    last = std::move(_impl->pages[id]);
    _impl->pages.erase(id);
  }
}

void PhBrowserHost::tell(const PhBrowserPage *page, PhArchive command) {
  std::lock_guard lock(_impl->mutex);
  const int id = _impl->idOf(page);
  if (!id || !_impl->ready)
    return;
  command["page"] = id;
  _impl->lines.push_back(command.toJson());
  _impl->changed.notify_all();
}

void PhBrowserHost::shutdown() {
  std::jthread thread;
  {
    std::lock_guard lock(_impl->mutex);
    thread = std::move(_impl->thread);
  }
  if (thread.joinable()) {
    thread.request_stop();
    thread.join();
  }
}
