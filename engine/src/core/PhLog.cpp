#include "PhLog.hpp"
#include <memory>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>
#include <vector>

namespace PhLog {

namespace {
std::shared_ptr<spdlog::logger> s_logger;
}

void initialize(const std::string &logFile) {
  std::vector<spdlog::sink_ptr> sinks;
  sinks.push_back(std::make_shared<spdlog::sinks::stderr_color_sink_mt>());
  sinks.push_back(std::make_shared<spdlog::sinks::rotating_file_sink_mt>(
      logFile, 1024 * 1024 * 8, 3));

  s_logger =
      std::make_shared<spdlog::logger>("phantom", sinks.begin(), sinks.end());
  s_logger->set_level(spdlog::level::trace);
  s_logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%^%l%$] [%s:%#] %v");
  spdlog::register_logger(s_logger);
}

void finalize() {
  spdlog::drop_all();
  s_logger.reset();
}

spdlog::logger &get() {
  // Fall back to a minimal stderr logger so headless/test usage (no explicit
  // initialize()) never dereferences a null logger. Diagnostics go to stderr so
  // stdout stays clean for protocol output (e.g. the MCP stdio server).
  if (!s_logger) {
    s_logger = spdlog::stderr_color_mt("phantom");
    s_logger->set_level(spdlog::level::trace);
  }
  return *s_logger;
}

void addSink(spdlog::sink_ptr sink) {
  // Through get(), so a sink added before the first log call is kept rather
  // than silently dropped: the caller has no way to tell the difference, and
  // the lazy logger there exists for exactly this ordering.
  if (sink)
    get().sinks().push_back(std::move(sink));
}

} // namespace PhLog
