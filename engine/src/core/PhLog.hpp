#pragma once

#include "reflection/PhApi.hpp"

#include <chrono>
#include <format>
#include <memory>
#include <string>
#include <string_view>

// The engine's log. What writes it is the engine's own business: nothing here
// names the library behind it, so a module logs -- and reads the log through a
// Sink -- with the engine's DLL alone, and a module whose own dependencies
// carry another copy of that library (an SDK's static libraries, a ROS
// installation) cannot collide with it.
namespace PhLog {

// Least to most severe. The values are fixed: the editor keeps a level as an
// int, and orders by it.
enum class Level { Trace, Debug, Info, Warn, Error, Critical };

// One line as it reaches a sink. Everything in it is borrowed for the call: a
// sink that keeps any of it copies it.
struct Record {
  Level level = Level::Info;
  std::chrono::system_clock::time_point time;
  std::string_view message;
  // Where it was logged from: the source file and line of PH_LOG_*, or the
  // place logAt named. Empty, and line 0, when it names none.
  std::string_view file;
  int line = 0;
};

// Receives every line logged after it is added, until finalize(), from
// whichever thread logged it. Calls to one sink never overlap; anything the
// sink shares with another thread is its own to guard.
class Sink {
public:
  virtual ~Sink() = default;
  virtual void write(const Record &record) = 0;
};

PH_API void initialize(const std::string &logFile = "phantom.log");
PH_API void finalize();
PH_API void addSink(std::shared_ptr<Sink> sink);

// "trace", "debug", "info", "warning", "error", "critical": as the log file
// names them.
PH_API std::string_view levelName(Level level);

// Logs a message that belongs to a place other than the calling C++ line: a
// script frame, a shader, a data file. `file` is an absolute path; null or
// empty, with line 0, for none.
PH_API void logAt(Level level, const char *file, int line,
                  std::string_view message);
inline void logAt(Level level, const std::string &file, int line,
                  std::string_view message) {
  logAt(level, file.c_str(), line, message);
}

// Formats as std::vformat, then logs as logAt. Never throws: a message that
// cannot be formatted is logged as that, with its format string.
PH_API void vlog(Level level, const char *file, int line,
                 std::string_view format, std::format_args args);

// What PH_LOG_* expand to: std::format's rules, checked when compiled.
template <typename... Args>
void log(Level level, const char *file, int line,
         std::format_string<Args...> format, Args &&...args) {
  vlog(level, file, line, format.get(), std::make_format_args(args...));
}
// A message with no arguments is the text itself, braces and all, as it was
// before the engine formatted it: the non-template overload wins the tie.
inline void log(Level level, const char *file, int line,
                std::string_view message) {
  logAt(level, file, line, message);
}

// The module a source file belongs to, by the same rule as reflection modules
// (engine/src/scene/3d -> Scene3d, plugins/PhantomNDI -> NDI, editor ->
// Editor). Empty when the path is none of these, e.g. a project script.
PH_API std::string categoryOf(std::string_view file);

} // namespace PhLog

#define PH_LOG_AT_(level, ...)                                                 \
  ::PhLog::log(::PhLog::Level::level, __FILE__, __LINE__, __VA_ARGS__)
#define PH_LOG_TRACE(...) PH_LOG_AT_(Trace, __VA_ARGS__)
#define PH_LOG_DEBUG(...) PH_LOG_AT_(Debug, __VA_ARGS__)
#define PH_LOG_INFO(...) PH_LOG_AT_(Info, __VA_ARGS__)
#define PH_LOG_WARN(...) PH_LOG_AT_(Warn, __VA_ARGS__)
#define PH_LOG_ERROR(...) PH_LOG_AT_(Error, __VA_ARGS__)
#define PH_LOG_CRITICAL(...) PH_LOG_AT_(Critical, __VA_ARGS__)
