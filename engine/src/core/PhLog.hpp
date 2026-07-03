#pragma once

#include "PhApi.hpp"
#include <spdlog/spdlog.h>
#include <string>

namespace PhLog {

PH_API void initialize(const std::string &logFile = "phantom.log");
PH_API void finalize();
PH_API spdlog::logger &get();
PH_API void addSink(spdlog::sink_ptr sink);

} // namespace PhLog

#define PH_LOG_TRACE(...) PhLog::get().trace(__VA_ARGS__)
#define PH_LOG_DEBUG(...) PhLog::get().debug(__VA_ARGS__)
#define PH_LOG_INFO(...) PhLog::get().info(__VA_ARGS__)
#define PH_LOG_WARN(...) PhLog::get().warn(__VA_ARGS__)
#define PH_LOG_ERROR(...) PhLog::get().error(__VA_ARGS__)
#define PH_LOG_CRITICAL(...) PhLog::get().critical(__VA_ARGS__)
