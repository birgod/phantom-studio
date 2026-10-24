#include "PhAiProvider.hpp"
#include "PhApiAgent.hpp"
#include "PhMcpServer.hpp"

std::unique_ptr<PhAgentBackend>
PhAiProvider::createAgent(const PhAgentEnvironment &environment) {
  if (!environment.ai || !environment.mcp)
    return nullptr;
  auto agent =
      std::make_unique<PhApiAgent>(*environment.ai, environment.mcp->catalog());
  agent->setProvider(name());
  agent->setMaxIterations(environment.maxIterations);
  return agent;
}
