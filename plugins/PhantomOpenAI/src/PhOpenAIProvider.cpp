#include "PhOpenAIProvider.hpp"

#include <math/PhRandom.hpp>
#include <network/PhHttpClient.hpp>
#include <os/PhProcess.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhCodexAgent.hpp"
#include "PhOpenAIApi.hpp"
#include "PhOpenAIProtocol.hpp"
#include "PhOpenAISettings.hpp"

#include <algorithm>
#include <cstdlib>
#include <vector>

namespace {
constexpr const char *kDefaultModel = "gpt-5.5";

std::string configuredModel() {
  if (const auto *settings = PhSettingsServer::section<PhOpenAISettings>();
      settings && !settings->model.empty())
    return settings->model;
  return kDefaultModel;
}
constexpr const char *kEmbeddingModel = "text-embedding-3-small";

using Json = PhArchive;

std::string lastUserText(const PhAiRequest &request) {
  for (auto it = request.messages.rbegin(); it != request.messages.rend(); ++it)
    if (it->role == PhAiRole::User)
      return it->content;
  return {};
}

std::vector<std::string> uniqueSortedModels(std::vector<std::string> models,
                                            const std::string &fallback) {
  if (!fallback.empty())
    models.push_back(fallback);
  std::sort(models.begin(), models.end());
  models.erase(std::unique(models.begin(), models.end()), models.end());
  return models;
}

std::vector<std::string> readCodexAppServerModels() {
  PhProcess proc;
  if (!proc.start(PhCodexAgent::kProgram, {"app-server"}))
    return {};

  const Json initialize = Json::object(
      {{"jsonrpc", "2.0"},
       {"id", 1},
       {"method", "initialize"},
       {"params",
        Json::object({{"clientInfo", Json::object({{"name", "PhantomStudio"},
                                                   {"version", "0"}})},
                      {"protocolVersion", "2025-06-18"},
                      {"capabilities", Json::object()}})}});
  const Json initialized = Json::object({{"jsonrpc", "2.0"},
                                         {"method", "initialized"},
                                         {"params", Json::object()}});
  const Json list = Json::object({{"jsonrpc", "2.0"},
                                  {"id", 2},
                                  {"method", "model/list"},
                                  {"params", Json::object()}});

  proc.writeLine(initialize.toJson());
  proc.writeLine(initialized.toJson());
  proc.writeLine(list.toJson());

  std::vector<std::string> models;
  std::string line;
  while (proc.readLine(line)) {
    bool ok = false;
    const Json j = Json::fromJson(line, &ok);
    if (!ok || j.value("id", 0) != 2)
      continue;
    for (const auto &item : j["result"]["data"].elements()) {
      if (item.value("hidden", false))
        continue;
      const std::string model = item.value("model", item.value("id", ""));
      if (!model.empty())
        models.push_back(model);
    }
    break;
  }
  proc.terminate();
  return uniqueSortedModels(std::move(models), {});
}
} // namespace

std::string PhOpenAIProvider::defaultModel() const { return configuredModel(); }

std::vector<std::string> PhOpenAIProvider::modelNames() const {
  const std::string key = PhOpenAIApi::key();
  if (PhOpenAIApi::missingKey(key))
    return {configuredModel()};

  PhHttpClient client = PhOpenAIApi::client(key, 5, 20);
  const PhHttpClient::Response resp = client.get("/v1/models");
  if (!resp.ok())
    return {configuredModel()};

  bool ok = false;
  const Json j = Json::fromJson(resp.body, &ok);
  if (!ok)
    return {configuredModel()};

  std::vector<std::string> models;
  for (const auto &item : j["data"].elements()) {
    const std::string id = item.value("id", std::string());
    if (!id.empty())
      models.push_back(id);
  }
  return uniqueSortedModels(std::move(models), configuredModel());
}

PhAiResponse PhOpenAIProvider::complete(const PhAiRequest &request) {
  PhAiResponse out;

  const std::string key = PhOpenAIApi::key();
  if (PhOpenAIApi::missingKey(key)) {
    out.errorMessage = PhOpenAIApi::kNoKey;
    return out;
  }

  const Json body = PhOpenAIProtocol::buildRequest(request, configuredModel());

  PhHttpClient client = PhOpenAIApi::client(key, 10, 600);
  client.setStopToken(request.stop);
  const PhHttpClient::Response resp =
      client.post("/v1/responses", body.toJson(), "application/json");

  if (!resp.ok()) {
    out.errorMessage = "HTTP " + std::to_string(resp.status) +
                       (resp.body.empty() ? "" : ": " + resp.body);
    return out;
  }

  return PhOpenAIProtocol::readResponse(Json::fromJson(resp.body));
}

std::vector<float> PhOpenAIProvider::embed(const std::string &text) {
  const std::string key = PhOpenAIApi::key();
  if (PhOpenAIApi::missingKey(key))
    return {};

  Json body;
  body["model"] = kEmbeddingModel;
  body["input"] = text;

  PhHttpClient client = PhOpenAIApi::client(key, 10, 120);
  const PhHttpClient::Response resp =
      client.post("/v1/embeddings", body.toJson(), "application/json");
  if (!resp.ok())
    return {};

  bool ok = false;
  const Json j = Json::fromJson(resp.body, &ok);
  if (!ok)
    return {};

  const Json &vec = j["data"][0]["embedding"];
  if (!vec.isArray())
    return {};

  std::vector<float> out;
  out.reserve(vec.size());
  for (const auto &v : vec.elements())
    out.push_back(v.as<float>());
  return out;
}

std::string PhCodexProvider::defaultModel() const { return {}; }

std::vector<std::string> PhCodexProvider::modelNames() const {
  std::vector<std::string> models = readCodexAppServerModels();
  return models.empty() ? std::vector<std::string>{"gpt-5.5"}
                        : std::move(models);
}

PhAiResponse PhCodexProvider::complete(const PhAiRequest &request) {
  PhCodexAgent agent;
  agent.setModel(request.model);
  return agent.completeTurn({lastUserText(request), {}});
}

std::unique_ptr<PhAgentBackend>
PhCodexProvider::createAgent(const PhAgentEnvironment &environment) {
  auto agent = std::make_unique<PhCodexAgent>();
  agent->setMcpServer(environment.mcp);
  agent->setWorkingDirectory(environment.workingDirectory);
  return agent;
}
