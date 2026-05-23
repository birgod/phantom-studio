#pragma once

#include "PhApi.hpp"
#include <spdlog/spdlog.h>
#include <string>

namespace PhLogger {

PH_API void initialize(const std::string &logFile = "phantom.log");
PH_API void finalize();
PH_API spdlog::logger &get();
PH_API void addSink(spdlog::sink_ptr sink);

} // namespace PhLogger

#define PH_LOG_TRACE(...) PhLogger::get().trace(__VA_ARGS__)
#define PH_LOG_DEBUG(...) PhLogger::get().debug(__VA_ARGS__)
#define PH_LOG_INFO(...) PhLogger::get().info(__VA_ARGS__)
#define PH_LOG_WARN(...) PhLogger::get().warn(__VA_ARGS__)
#define PH_LOG_ERROR(...) PhLogger::get().error(__VA_ARGS__)
#define PH_LOG_CRITICAL(...) PhLogger::get().critical(__VA_ARGS__)
