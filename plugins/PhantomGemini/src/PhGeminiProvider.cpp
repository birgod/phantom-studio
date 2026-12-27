#include "PhGeminiProvider.hpp"

#include <network/PhHttpClient.hpp>
#include <os/PhProcess.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhAntigravityAgent.hpp"
#include "PhGeminiApi.hpp"
#include "PhGeminiProtocol.hpp"
#include "PhGeminiSettings.hpp"

#include <chrono>
#include <cstdlib>
#include <exception>
#include <vector>

namespace {
constexpr const char *kEmbeddingModel = "gemini-embedding-2";

using Json = PhArchive;

std::vector<std::string> readAntigravityModels(std::stop_token stop) {
  PhProcess proc;
  if (!proc.start(PhAntigravityAgent::kProgram, {"models"}))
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
    line = PhGeminiProtocol::modelSlug(line);
    if (!line.empty())
      models.push_back(line);
  }
  if (proc.isRunning() && std::chrono::steady_clock::now() >= deadline) {
    proc.terminate();
    return {};
  }
  const int exitCode = proc.wait();
  return exitCode == 0 ? models : std::vector<std::string>{};
}
} // namespace

std::string PhGeminiProvider::defaultModel() const {
  return PhGeminiApi::defaultModel();
}

std::vector<std::string> PhGeminiProvider::modelNames(std::stop_token) const {
  return PhGeminiApi::models();
}

PhAiResponse PhGeminiProvider::complete(const PhAiRequest &request) {
  PhAiResponse out;

  const std::string key = PhGeminiApi::key();
  if (key.empty()) {
    out.errorMessage = PhGeminiApi::kNoKey;
    return out;
  }

  Json body;
  try {
    body = PhGeminiProtocol::buildRequest(request, defaultModel());
  } catch (const std::exception &error) {
    out.errorMessage = std::string("invalid Gemini request: ") + error.what();
    return out;
  }

  PhHttpClient client("https://generativelanguage.googleapis.com");
  client.setConnectionTimeout(10);
  client.setReadTimeout(600);
  phAiHttpDefaults(client, request.stop);
  const PhHttpClient::Response resp =
      client.post("/v1beta/interactions", body.toJson(), "application/json",
                  {{"x-goog-api-key", key}});

  if (!resp.ok()) {
    out.errorMessage = "HTTP " + std::to_string(resp.status) +
                       (resp.body.empty() ? "" : ": " + resp.body);
    return out;
  }

  return PhGeminiProtocol::readResponse(Json::fromJson(resp.body));
}

std::vector<float> PhGeminiProvider::embed(const std::string &text) {
  const std::string key = PhGeminiApi::key();
  if (key.empty())
    return {};

  Json body;
  body["content"] =
      Json::object({{"parts", Json::array({Json::object({{"text", text}})})}});

  PhHttpClient client("https://generativelanguage.googleapis.com");
  client.setConnectionTimeout(10);
  client.setReadTimeout(120);
  phAiHttpDefaults(client);
  const PhHttpClient::Response resp = client.post(
      std::string("/v1beta/models/") + kEmbeddingModel + ":embedContent",
      body.toJson(), "application/json", {{"x-goog-api-key", key}});
  if (!resp.ok())
    return {};

  const Json j = Json::fromJson(resp.body);
  const Json &values = j["embedding"]["values"];
  if (!values.isArray())
    return {};

  std::vector<float> out;
  out.reserve(values.size());
  for (const auto &v : values.elements()) {
    if (!v.isNumber())
      return {};
    out.push_back(v.as<float>());
  }
  return out;
}

std::string PhAntigravityProvider::defaultModel() const { return {}; }

std::vector<std::string>
PhAntigravityProvider::modelNames(std::stop_token stop) const {
  // None when the CLI cannot say: its models change, and it refuses one it no
  // longer has.
  return readAntigravityModels(std::move(stop));
}

PhAiResponse PhAntigravityProvider::complete(const PhAiRequest &request) {
  return complete(request, {});
}

PhAiResponse PhAntigravityProvider::complete(const PhAiRequest &request,
                                             const TokenCallback &onToken) {
  return PhAntigravityAgent().complete(request, onToken);
}

std::unique_ptr<PhAgentBackend>
PhAntigravityProvider::createAgent(const PhAgentEnvironment &environment) {
  auto agent = std::make_unique<PhAntigravityAgent>();
  agent->setMcpServer(environment.mcp);
  agent->setWorkingDirectory(environment.workingDirectory);
  return agent;
}
