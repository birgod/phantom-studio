#include "scripting/PhScriptPackageTool.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "scripting/PhScriptDomain.hpp"
#include "scripting/PhScriptingServer.hpp"

#include <deque>
#include <format>
#include <utility>

PhScriptToolResult phRunScriptTool(const std::string &program,
                                   const std::vector<std::string> &args,
                                   std::stop_token stop,
                                   const PhScriptToolOptions &options) {
  PhScriptToolResult result;
  PhProcess process;
  process.setProcessGroup(true);
  if (!process.start(program, args, options.environment, options.unset,
                     options.directory)) {
    result.output = "Could not run " + program;
    return result;
  }
  std::deque<std::string> tail;
  std::string line;
  const auto keep = [&] {
    if (line.empty())
      return;
    tail.push_back(std::move(line));
    if (options.keepLines && tail.size() > options.keepLines)
      tail.pop_front();
  };
  const auto started = std::chrono::steady_clock::now();
  while (true) {
    const bool late =
        options.timeout.count() > 0 &&
        std::chrono::steady_clock::now() - started > options.timeout;
    if (late || stop.stop_requested()) {
      process.terminate();
      process.wait();
      result.stopped = !late;
      if (late)
        result.output = std::format("{} did not answer in {} seconds", program,
                                    options.timeout.count());
      return result;
    }
    if (process.readLineFor(line, std::chrono::milliseconds(200)))
      keep();
    else if (!process.isRunning())
      break;
  }
  while (process.readLineFor(line, std::chrono::milliseconds(0)))
    keep();
  result.code = process.wait();
  for (const std::string &kept : tail)
    result.output += kept + "\n";
  return result;
}

PhScriptPackageStatus phScriptPackagesFailed(const std::string &language,
                                             std::string message,
                                             std::string output) {
  PhScriptPackageStatus status;
  status.state = PhScriptPackageState::Failed;
  status.diagnostic = PhDiagnostic::error(std::move(message));
  status.output = std::move(output);
  PH_LOG_ERROR("{}: {}\n{}", language, status.diagnostic.message,
               status.output);
  return status;
}

void phRebuildScripts(const std::string &language) {
  PhEngine::instance().post([language] {
    auto *scripting = PhEngine::instance().findSubsystem<PhScriptingServer>();
    if (!scripting || !scripting->hasLanguage(language))
      return;
    if (auto domain = scripting->domain(language))
      for (const std::string &moduleId : domain->moduleIds())
        scripting->queueReload(moduleId);
  });
}
