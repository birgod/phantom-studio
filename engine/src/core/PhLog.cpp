#include "core/PhLog.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <memory>
#include <mutex>
#include <vector>

#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

namespace PhLog {

namespace {
std::shared_ptr<spdlog::logger> s_logger;
// What get() reads without the lock. ⚠️ Two threads logging before
// initialize() (devices opening at once in a test) both made the stand-in,
// and the second registration under the same name threw and ended the process.
std::atomic<spdlog::logger *> s_current{nullptr};
std::mutex s_mutex;
} // namespace

void initialize(const std::string &logFile) {
  std::lock_guard lock(s_mutex);
  std::vector<spdlog::sink_ptr> sinks;
  sinks.push_back(std::make_shared<spdlog::sinks::stderr_color_sink_mt>());
  sinks.push_back(std::make_shared<spdlog::sinks::rotating_file_sink_mt>(
      logFile, 1024 * 1024 * 8, 3));

  s_logger =
      std::make_shared<spdlog::logger>("phantom", sinks.begin(), sinks.end());
  s_logger->set_level(spdlog::level::trace);
  s_logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%^%l%$] [%s:%#] %v");
  // ⚠️ Flushed as it is written, not when the file buffer happens to fill.
  // Left to the buffer, the log reached the file 4KB at a time: the last lines
  // before a crash or a killed process -- the ones a log is read for -- were
  // never written, and a quiet session wrote nothing at all until it exited.
  // Info and above go at once; debug and trace, which can come by the
  // thousand, within a second.
  s_logger->flush_on(spdlog::level::info);
  // ⚠️ Anything logged before this made the stand-in (get()), registered under
  // the same name: registering again threw, and took the engine's
  // initialization with it.
  spdlog::drop("phantom");
  spdlog::register_logger(s_logger);
  s_current = s_logger.get();
  spdlog::flush_every(std::chrono::seconds(1));
}

void finalize() {
  std::lock_guard lock(s_mutex);
  s_current = nullptr;
  spdlog::drop_all();
  s_logger.reset();
}

spdlog::logger &get() {
  // Fall back to a minimal stderr logger so headless/test usage (no explicit
  // initialize()) never dereferences a null logger. Diagnostics go to stderr so
  // stdout stays clean for protocol output (e.g. the MCP stdio server).
  if (spdlog::logger *logger = s_current.load(std::memory_order_acquire))
    return *logger;
  std::lock_guard lock(s_mutex);
  if (!s_logger) {
    s_logger = spdlog::stderr_color_mt("phantom");
    s_logger->set_level(spdlog::level::trace);
  }
  s_current = s_logger.get();
  return *s_logger;
}

void addSink(spdlog::sink_ptr sink) {
  // Through get(), so a sink added before the first log call is kept rather
  // than silently dropped: the caller has no way to tell the difference, and
  // the lazy logger there exists for exactly this ordering.
  if (sink)
    get().sinks().push_back(std::move(sink));
}

void logAt(spdlog::level::level_enum level, const std::string &file, int line,
           std::string_view message) {
  // Sinks format synchronously, so the borrowed filename outlives its use.
  get().log(spdlog::source_loc{file.c_str(), line, ""}, level,
            spdlog::string_view_t(message.data(), message.size()));
}

std::string categoryOf(std::string_view file) {
  std::string path(file);
  std::replace(path.begin(), path.end(), '\\', '/');

  auto after = [&path](std::string_view marker) -> std::string_view {
    const size_t at = path.rfind(marker);
    if (at == std::string::npos)
      return {};
    return std::string_view(path).substr(at + marker.size());
  };
  auto head = [](std::string_view rest) {
    const size_t slash = rest.find('/');
    return slash == std::string_view::npos ? std::string_view{}
                                           : rest.substr(0, slash);
  };

  if (std::string_view rest = after("/plugins/Phantom"); !rest.empty())
    return std::string(head(rest));
  if (!after("/editor/src/").empty())
    return "Editor";

  std::string_view rest = after("/engine/src/");
  if (rest.empty())
    return {};
  std::string_view group = head(rest);
  if (group.empty())
    return "Engine"; // engine/src itself holds PhEngine, which has no module

  // device/ is a layer, not a module: what is in it is grouped one folder down
  // (device/rfid is RFID). Its own files keep the layer's name.
  if (group == "device") {
    const std::string_view inner = head(rest.substr(group.size() + 1));
    if (!inner.empty()) {
      rest = rest.substr(group.size() + 1);
      group = inner;
    }
  }

  // Acronyms keep their spelling as modules do; the rest capitalise.
  static const std::pair<std::string_view, std::string_view> kAcronyms[] = {
      {"ai", "AI"}, {"ml", "ML"}, {"rfid", "RFID"}};
  for (const auto &[dir, name] : kAcronyms)
    if (group == dir)
      return std::string(name);

  std::string name(group);
  name[0] =
      static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
  // Under scene/ the kind is part of the name: Scene3d, SceneComposite,
  // SceneGraph.
  if (group == "scene") {
    const std::string_view kind = head(rest.substr(group.size() + 1));
    if (kind == "3d")
      name += kind;
    else if (kind == "composite")
      name += "Composite";
    else if (kind == "graph")
      name += "Graph";
  }
  return name;
}

} // namespace PhLog
