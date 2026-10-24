#include "PhAiProvider.hpp"
#include "PhApiAgent.hpp"
#include "PhMcpServer.hpp"

PhAiResponse PhAiProvider::transcribe(const PhAiTranscriptionRequest &) {
  PhAiResponse response;
  response.errorMessage = displayName() + " cannot transcribe speech";
  return response;
}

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
