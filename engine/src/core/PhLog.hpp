#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <string_view>

#include <spdlog/spdlog.h>

namespace PhLog {

PH_API void initialize(const std::string &logFile = "phantom.log");
PH_API void finalize();
PH_API spdlog::logger &get();
PH_API void addSink(spdlog::sink_ptr sink);

// Logs a message that belongs to a place other than the calling C++ line: a
// script frame, a shader, a data file. `file` is an absolute path.
PH_API void logAt(spdlog::level::level_enum level, const std::string &file,
                  int line, std::string_view message);

// The module a source file belongs to, by the same rule as reflection modules
// (engine/src/scene/3d -> Scene3d, plugins/PhantomNDI -> NDI, editor ->
// Editor). Empty when the path is none of these, e.g. a project script.
PH_API std::string categoryOf(std::string_view file);

} // namespace PhLog

#define PH_LOG_AT_(level, ...)                                                 \
  PhLog::get().log(spdlog::source_loc{__FILE__, __LINE__, SPDLOG_FUNCTION},    \
                   level, __VA_ARGS__)
#define PH_LOG_TRACE(...) PH_LOG_AT_(spdlog::level::trace, __VA_ARGS__)
#define PH_LOG_DEBUG(...) PH_LOG_AT_(spdlog::level::debug, __VA_ARGS__)
#define PH_LOG_INFO(...) PH_LOG_AT_(spdlog::level::info, __VA_ARGS__)
#define PH_LOG_WARN(...) PH_LOG_AT_(spdlog::level::warn, __VA_ARGS__)
#define PH_LOG_ERROR(...) PH_LOG_AT_(spdlog::level::err, __VA_ARGS__)
#define PH_LOG_CRITICAL(...) PH_LOG_AT_(spdlog::level::critical, __VA_ARGS__)
