#include "PhOpenCodeProvider.hpp"

#include <os/PhProcess.hpp>
#include "PhOpenCodeAgent.hpp"

#include <chrono>

std::string PhOpenCodeProvider::modelName(const std::string &line) {
  const auto start = line.find_first_not_of(" \t\r\n");
  if (start == std::string::npos)
    return {};
  const auto name =
      line.substr(start, line.find_last_not_of(" \t\r\n") - start + 1);
  const auto slash = name.find('/');
  if (slash == 0 || slash == std::string::npos || slash + 1 == name.size() ||
      name.find_first_of(" \t") != std::string::npos)
    return {};
  return name;
}

std::vector<std::string>
PhOpenCodeProvider::modelNames(std::stop_token stop) const {
  PhProcess proc;
  // Standalone: it would leave its background service running otherwise.
  if (!proc.start(PhOpenCodeAgent::kProgram, {"models", "--standalone"}))
    return {};
  const std::stop_callback ended(stop, [&proc] { proc.terminate(); });
  proc.closeStdin();

  std::vector<std::string> models;
  std::string line;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(15);
  while (!stop.stop_requested() &&
         std::chrono::steady_clock::now() < deadline) {
    if (!proc.readLineFor(line, std::chrono::milliseconds(500))) {
      if (!proc.isRunning())
        break;
      continue;
    }
    if (auto name = modelName(line); !name.empty())
      models.push_back(std::move(name));
  }
  if (proc.isRunning())
    proc.terminate();
  return models;
}

PhAiResponse PhOpenCodeProvider::complete(const PhAiRequest &request) {
  return complete(request, {});
}

PhAiResponse PhOpenCodeProvider::complete(const PhAiRequest &request,
                                          const TokenCallback &onToken) {
  PhOpenCodeAgent agent;
  // Nobody is there to approve anything.
  agent.setReplacesBuiltInAgent(true);
  agent.setTools({false, {}});
  return agent.complete(request, onToken);
}

std::unique_ptr<PhAgentBackend>
PhOpenCodeProvider::createAgent(const PhAgentEnvironment &environment) {
  auto agent = std::make_unique<PhOpenCodeAgent>();
  agent->setMcpServer(environment.mcp);
  agent->setWorkingDirectory(environment.workingDirectory);
  return agent;
}
