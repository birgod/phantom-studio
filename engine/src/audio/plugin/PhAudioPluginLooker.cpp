#include "audio/plugin/PhAudioPluginLooker.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "core/PhProviderServer.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhProcess.hpp"
#include "plugin/PhPluginServer.hpp"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <iostream>
#include <string_view>
#include <system_error>
#include <utility>

#include <nlohmann/json.hpp>

#if defined(__APPLE__)
#include <ApplicationServices/ApplicationServices.h>
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace fs = std::filesystem;
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

namespace {

// Before each line the process means for us: plugins print there too.
constexpr std::string_view kMark = "@phantom-audio-plugins ";
// Until it is ready for the first. Long, for a computer that has much to do.
constexpr auto kStartsWithin = 60s;
// Some look for a licence, or for the hundred plugins they are made of.
constexpr auto kPatience = 120s;
// Read at a time, however much a plugin prints.
constexpr int kLines = 200;
constexpr size_t kSaid = 300;

std::string written(const Json &json) {
  // A plugin may call itself anything, in whatever letters.
  return json.dump(-1, ' ', false, Json::error_handler_t::replace);
}

} // namespace

struct PhAudioPluginLooker::Impl {
  std::string format;
  std::string bundle;
  fs::path folder;
  std::string program;
  std::chrono::milliseconds patience = kPatience;

  std::unique_ptr<PhProcess> process;
  bool ready = false; // for one
  bool asked = false; // for `path`
  int answers = 0;    // of this process
  Clock::time_point since;
  std::string path; // empty when there is none to look into
  std::string said; // the last thing it printed
  bool unable = false;

  void end() {
    process.reset();
    ready = asked = false;
    answers = 0;
  }
  void giveUp(const std::string &why) {
    PH_LOG_INFO("Audio plugins: {} plugins are looked into in this program: {}",
                format, why);
    end();
    unable = true;
  }
  bool start() {
    std::error_code error;
    if (!fs::is_regular_file(PhFilePath::fromUtf8(program), error)) {
      giveUp(std::format("there is no {}", program));
      return false;
    }
    fs::create_directories(folder, error);
    process = std::make_unique<PhProcess>();
    // What a plugin starts goes with it.
    process->setProcessGroup(true);
    if (!process->start(program, {kFlag, bundle, PhFilePath::toUtf8(folder)})) {
      giveUp(std::format("{} did not start", program));
      return false;
    }
    since = Clock::now();
    return true;
  }
  void ask() {
    // One that is over by now is seen as such in the next poll().
    process->writeLine(written({{"format", format}, {"path", path}}));
    asked = true;
    since = Clock::now();
  }
  Found lost(std::string why) {
    if (!said.empty())
      why += std::format(" (it last said: {})", said);
    end();
    path.clear();
    Found found;
    found.survived = false;
    found.why = std::move(why);
    return found;
  }
  // A line of its own; nothing when it was none that answers.
  std::optional<Found> read(std::string_view line) {
    if (!line.starts_with(kMark)) {
      if (!line.empty()) {
        said = line.substr(0, kSaid);
        PH_LOG_DEBUG("Audio plugins: {}", said);
      }
      return std::nullopt;
    }
    const Json json = Json::parse(line.substr(kMark.size()), nullptr, false);
    if (!json.is_object())
      return std::nullopt;
    try {
      if (!ready) {
        if (json.value("ready", false)) {
          ready = true;
          said.clear(); // of itself, until now
        } else {
          giveUp(json.value("why", "it cannot be done elsewhere"));
        }
        return std::nullopt;
      }
      if (!asked || !json.contains("plugins"))
        return std::nullopt;
      Found found;
      for (const Json &plugin : json.at("plugins")) {
        PhAudioPluginInfo info;
        info.id = plugin.at("id").get<std::string>();
        info.name = plugin.value("name", "");
        info.vendor = plugin.value("vendor", "");
        info.version = plugin.value("version", "");
        info.instrument = plugin.value("instrument", false);
        found.plugins.push_back(std::move(info));
      }
      for (const Json &warning : json.value("warnings", Json::array()))
        PH_LOG_WARN("{}", warning.get<std::string>());
      ++answers;
      asked = false;
      path.clear();
      return found;
    } catch (const Json::exception &) {
      return std::nullopt; // not from us, for all its looks
    }
  }
};

PhAudioPluginLooker::PhAudioPluginLooker(std::string format, std::string bundle,
                                         fs::path folder, std::string program)
    : _impl(std::make_unique<Impl>()) {
  _impl->format = std::move(format);
  _impl->bundle = std::move(bundle);
  _impl->folder = std::move(folder);
  _impl->program = std::move(program);
}
PhAudioPluginLooker::~PhAudioPluginLooker() = default;

const std::string &PhAudioPluginLooker::format() const { return _impl->format; }
void PhAudioPluginLooker::setPatience(std::chrono::milliseconds patience) {
  _impl->patience = patience;
}
bool PhAudioPluginLooker::isUnable() const { return _impl->unable; }

void PhAudioPluginLooker::look(const std::string &path) {
  _impl->path = path;
  _impl->said.clear();
}

std::optional<PhAudioPluginLooker::Found> PhAudioPluginLooker::poll() {
  Impl &impl = *_impl;
  if (impl.path.empty() || impl.unable)
    return std::nullopt;
  if (!impl.process && !impl.start())
    return std::nullopt;
  if (impl.ready && !impl.asked)
    impl.ask();

  // Before what it printed is read: it may have answered and then ended.
  const bool running = impl.process->isRunning();
  std::string line;
  int lines = 0;
  for (; lines < kLines && impl.process->readLineFor(line, 0ms); ++lines) {
    if (auto found = impl.read(line))
      return found;
    if (impl.unable)
      return std::nullopt;
    if (impl.ready && !impl.asked)
      impl.ask();
  }
  if (!running && lines < kLines) {
    if (!impl.ready) {
      impl.giveUp("the program for it ended at once");
      return std::nullopt;
    }
    // It may have been one before it that left something behind: asked again,
    // of a fresh one.
    if (impl.answers > 0) {
      impl.end();
      return std::nullopt;
    }
    return impl.lost("it ended the program that looked into it");
  }
  const auto passed = Clock::now() - impl.since;
  if (!impl.ready && passed > kStartsWithin)
    impl.giveUp("the program for it does not answer");
  else if (impl.ready && passed > impl.patience)
    return impl.lost("it did not come back");
  return std::nullopt;
}

std::string PhAudioPluginLooker::defaultProgram() {
#ifdef _WIN32
  constexpr const char *kName = "PhantomRuntime.exe";
#else
  constexpr const char *kName = "PhantomRuntime";
#endif
  const fs::path beside = PhFilePath::exeRoot() / kName;
#if defined(__APPLE__)
  // In the application's bundle exe:// is Resources, and programs are next to
  // that (cmake/PhInstall.cmake).
  std::error_code error;
  const fs::path bundled =
      (PhFilePath::exeRoot() / ".." / "MacOS" / kName).lexically_normal();
  if (!fs::exists(beside, error) && fs::exists(bundled, error))
    return PhFilePath::toUtf8(bundled);
#endif
  return PhFilePath::toUtf8(beside);
}

// --- The process ------------------------------------------------------------

namespace {

// What is logged while a plugin is looked into, for the log of the program
// that asked.
struct Warnings : PhLog::Sink {
  std::vector<std::string> lines;
  void write(const PhLog::Record &record) override {
    if (record.level >= PhLog::Level::Warn)
      lines.emplace_back(record.message);
  }
};

// Ended by a plugin, it says so by ending: no report, and no window that waits
// for a person.
void endQuietly() {
#ifdef _WIN32
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
               SEM_NOOPENFILEERRORBOX);
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
  for (const int signal : {SIGSEGV, SIGILL, SIGFPE, SIGABRT
#ifndef _WIN32
                           ,
                           SIGBUS, SIGTRAP
#endif
       })
    std::signal(signal, [](int) { std::_Exit(70); });
}

void answer(const Json &json) {
  // On a line of its own, whatever a plugin left standing before it.
  const std::string line = "\n" + std::string(kMark) + written(json) + "\n";
  std::fwrite(line.data(), 1, line.size(), stdout);
  std::fflush(stdout);
}

} // namespace

int PhAudioPluginLooker::serve(const std::string &bundle,
                               const std::string &folder) {
  endQuietly();
#if defined(__APPLE__)
  // Inside the application's bundle it would be one more of it in the Dock, as
  // soon as a plugin asks for the application it is in.
  ProcessSerialNumber self{0, kCurrentProcess};
  TransformProcessType(&self, kProcessTransformToUIElementApplication);
#endif
  const fs::path own = PhFilePath::fromUtf8(folder);
  PhFilePath::setUserRoot(own);
  PhFilePath::setCacheRoot(own / "cache");
  const auto warnings = std::make_shared<Warnings>();
  PhLog::addSink(warnings);

  // No more of the engine than a format needs to be there.
  auto &engine = PhEngine::instance();
  engine.registerSubsystem(std::make_unique<PhProviderServer>());
  engine.registerSubsystem(std::make_unique<PhPluginServer>());
  auto &providers = engine.getSubsystem<PhProviderServer>();
  auto &plugins = engine.getSubsystem<PhPluginServer>();
  providers.initialize();
  plugins.loadOnly(bundle);
  plugins.initializePlugins();
  if (providers.all<PhAudioPluginFormat>().empty()) {
    answer({{"ready", false},
            {"why", warnings->lines.empty() ? "it does not load elsewhere"
                                            : warnings->lines.back()}});
    std::_Exit(1);
  }
  answer({{"ready", true}});

  for (std::string line; std::getline(std::cin, line);) {
    const Json asked = Json::parse(line, nullptr, false);
    if (!asked.is_object())
      continue;
    warnings->lines.clear();
    Json found = Json::array();
    const std::string path = asked.value("path", "");
    try {
      if (const auto format =
              providers.find<PhAudioPluginFormat>(asked.value("format", "")))
        for (const PhAudioPluginInfo &info : format->look(path))
          found.push_back({{"id", info.id},
                           {"name", info.name},
                           {"vendor", info.vendor},
                           {"version", info.version},
                           {"instrument", info.instrument}});
    } catch (const std::exception &error) {
      PH_LOG_WARN("Audio plugins: {}: {}", path, error.what());
    }
    answer({{"plugins", std::move(found)}, {"warnings", warnings->lines}});
  }
  // Not through what plugins left to be done at the end.
  std::_Exit(0);
}
