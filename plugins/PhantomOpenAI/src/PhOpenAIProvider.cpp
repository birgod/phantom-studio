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
#include <chrono>
#include <cstdlib>
#include <vector>

namespace {
constexpr const char *kDefaultModel = "gpt-5.5";

// The setting, else gpt-5.5 at OpenAI; empty elsewhere, where the server's
// own models are not OpenAI's.
std::string configuredModel() {
  if (const auto *settings = PhSettingsServer::section<PhOpenAISettings>();
      settings && !settings->model.empty())
    return settings->model;
  return PhOpenAIApi::isOpenAI() ? kDefaultModel : "";
}

std::string embeddingModel() {
  if (const auto *settings = PhSettingsServer::section<PhOpenAISettings>();
      settings && !settings->embeddingModel.empty())
    return settings->embeddingModel;
  return "text-embedding-3-small";
}

using Json = PhArchive;

std::vector<std::string> uniqueSortedModels(std::vector<std::string> models,
                                            const std::string &fallback) {
  if (!fallback.empty())
    models.push_back(fallback);
  std::sort(models.begin(), models.end());
  models.erase(std::unique(models.begin(), models.end()), models.end());
  return models;
}

std::vector<std::string> readCodexAppServerModels(std::stop_token stop) {
  PhProcess proc;
  if (!proc.start(PhCodexAgent::kProgram, {"app-server"}))
    return {};
  const std::stop_callback ended(stop, [&proc] { proc.terminate(); });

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
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(15);
  while (!stop.stop_requested() &&
         std::chrono::steady_clock::now() < deadline) {
    if (!proc.readLineFor(line, std::chrono::milliseconds(500))) {
      if (!proc.isRunning())
        break;
      continue;
    }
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

std::vector<std::string>
PhOpenAIProvider::modelNames(std::stop_token stop) const {
  const std::string key = PhOpenAIApi::key();
  if (PhOpenAIApi::missingKey(key))
    return {configuredModel()};

  const std::string configured = configuredModel();
  const std::vector<std::string> onlyConfigured =
      configured.empty() ? std::vector<std::string>{}
                         : std::vector<std::string>{configured};
  PhHttpClient client = PhOpenAIApi::client(key, 5, 20);
  client.setStopToken(stop);
  const PhHttpClient::Response resp = client.get("/v1/models");
  if (!resp.ok())
    return onlyConfigured;

  bool ok = false;
  const Json j = Json::fromJson(resp.body, &ok);
  if (!ok)
    return onlyConfigured;

  std::vector<std::string> models;
  for (const auto &item : j["data"].elements()) {
    const std::string id = item.value("id", std::string());
    if (!id.empty())
      models.push_back(id);
  }
  return uniqueSortedModels(std::move(models), configured);
}

PhAiResponse PhOpenAIProvider::complete(const PhAiRequest &request) {
  PhAiResponse out;

  const std::string key = PhOpenAIApi::key();
  if (PhOpenAIApi::missingKey(key)) {
    out.errorMessage = PhOpenAIApi::kNoKey;
    return out;
  }

  std::string model = request.model.empty() ? configuredModel() : request.model;
  // Another server's models are its own: the first it has.
  if (model.empty())
    if (const auto models = modelNames(); !models.empty())
      model = models.front();
  if (model.empty()) {
    out.errorMessage = "The server at " + PhOpenAIApi::base() +
                       " names no model: set one in Settings > AI > OpenAI";
    return out;
  }

  const bool chat = PhOpenAIApi::chatCompletions();
  Json body = chat ? PhOpenAIProtocol::buildChatCompletion(request, model)
                   : PhOpenAIProtocol::buildRequest(request, model);
  // Encrypted reasoning is OpenAI's: another server may refuse the field.
  if (!chat && !PhOpenAIApi::isOpenAI())
    body.remove("include");
  if (const auto *settings = PhSettingsServer::section<PhOpenAISettings>();
      settings && !settings->reasoningEffort.empty()) {
    if (chat)
      body["reasoning_effort"] = settings->reasoningEffort;
    else
      body["reasoning"] = Json::object({{"effort", settings->reasoningEffort}});
  }

  PhHttpClient client = PhOpenAIApi::client(key, 10, 600);
  client.setStopToken(request.stop);
  const PhHttpClient::Response resp =
      client.post(chat ? "/v1/chat/completions" : "/v1/responses",
                  body.toJson(), "application/json");

  if (!resp.ok()) {
    out.errorMessage =
        resp.status == 0
            ? "No answer from " + PhOpenAIApi::base()
            : "HTTP " + std::to_string(resp.status) +
                  (resp.body.empty()
                       ? ""
                       : ": " + PhOpenAIProtocol::readError(resp.body));
    return out;
  }

  const Json reply = Json::fromJson(resp.body);
  return chat ? PhOpenAIProtocol::readChatCompletion(reply)
              : PhOpenAIProtocol::readResponse(reply);
}

std::vector<float> PhOpenAIProvider::embed(const std::string &text) {
  const std::string key = PhOpenAIApi::key();
  if (PhOpenAIApi::missingKey(key))
    return {};

  Json body;
  body["model"] = embeddingModel();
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

std::vector<std::string>
PhCodexProvider::modelNames(std::stop_token stop) const {
  // None when Codex cannot say: which models an account has changes, and one
  // it has not is refused.
  return readCodexAppServerModels(std::move(stop));
}

PhAiResponse PhCodexProvider::complete(const PhAiRequest &request) {
  return complete(request, {});
}

PhAiResponse PhCodexProvider::complete(const PhAiRequest &request,
                                       const TokenCallback &onToken) {
  return PhCodexAgent().complete(request, onToken);
}

std::unique_ptr<PhAgentBackend>
PhCodexProvider::createAgent(const PhAgentEnvironment &environment) {
  auto agent = std::make_unique<PhCodexAgent>();
  agent->setMcpServer(environment.mcp);
  agent->setWorkingDirectory(environment.workingDirectory);
  return agent;
}
