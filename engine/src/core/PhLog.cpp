#include "core/PhLog.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <exception>
#include <format>
#include <memory>
#include <mutex>
#include <vector>

#include <spdlog/sinks/base_sink.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

namespace PhLog {

namespace {

// Level is spdlog's own numbering, so one is the other by a cast.
static_assert(static_cast<int>(Level::Trace) == spdlog::level::trace);
static_assert(static_cast<int>(Level::Debug) == spdlog::level::debug);
static_assert(static_cast<int>(Level::Info) == spdlog::level::info);
static_assert(static_cast<int>(Level::Warn) == spdlog::level::warn);
static_assert(static_cast<int>(Level::Error) == spdlog::level::err);
static_assert(static_cast<int>(Level::Critical) == spdlog::level::critical);

spdlog::level::level_enum toSpdlog(Level level) {
  return static_cast<spdlog::level::level_enum>(level);
}

// A Sink as spdlog takes one. base_sink's mutex is what keeps one sink's
// calls from overlapping.
class SinkAdapter final : public spdlog::sinks::base_sink<std::mutex> {
public:
  explicit SinkAdapter(std::shared_ptr<Sink> sink) : _sink(std::move(sink)) {}

protected:
  void sink_it_(const spdlog::details::log_msg &msg) override {
    Record record;
    record.level = static_cast<Level>(msg.level);
    record.time = msg.time;
    record.message = std::string_view(msg.payload.data(), msg.payload.size());
    if (!msg.source.empty()) {
      record.file = msg.source.filename ? msg.source.filename : "";
      record.line = msg.source.line;
    }
    _sink->write(record);
  }
  void flush_() override {}

private:
  std::shared_ptr<Sink> _sink;
};

std::shared_ptr<spdlog::logger> s_logger;
// What get() reads without the lock. ⚠️ Two threads logging before
// initialize() (devices opening at once in a test) both made the stand-in,
// and the second registration under the same name threw and ended the process.
std::atomic<spdlog::logger *> s_current{nullptr};
std::mutex s_mutex;

spdlog::logger &logger() {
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
  // ⚠️ Anything logged before this made the stand-in (logger()), registered
  // under the same name: registering again threw, and took the engine's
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

void addSink(std::shared_ptr<Sink> sink) {
  // Through logger(), so a sink added before the first log call is kept rather
  // than silently dropped: the caller has no way to tell the difference, and
  // the lazy logger there exists for exactly this ordering.
  if (sink)
    logger().sinks().push_back(std::make_shared<SinkAdapter>(std::move(sink)));
}

std::string_view levelName(Level level) {
  const spdlog::string_view_t name =
      spdlog::level::to_string_view(toSpdlog(level));
  return std::string_view(name.data(), name.size());
}

void logAt(Level level, const char *file, int line, std::string_view message) {
  // Sinks format synchronously, so the borrowed filename outlives its use.
  logger().log(spdlog::source_loc{file ? file : "", file ? line : 0, ""},
               toSpdlog(level),
               spdlog::string_view_t(message.data(), message.size()));
}

void vlog(Level level, const char *file, int line, std::string_view format,
          std::format_args args) {
  // As spdlog did when it formatted: a log call is never what throws. The
  // format string is checked when compiled, but an argument can still refuse
  // at run time (a width out of range, a formatter that throws, no memory).
  std::string message;
  try {
    message = std::vformat(format, args);
  } catch (const std::exception &e) {
    message = "[could not format \"";
    message += format;
    message += "\": ";
    message += e.what();
    message += ']';
  }
  logAt(level, file, line, message);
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
