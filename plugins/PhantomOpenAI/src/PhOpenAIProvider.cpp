#include "PhOpenAIProvider.hpp"
#include "PhCodexAgent.hpp"
#include "PhOpenAIProtocol.hpp"
#include "PhOpenAISettings.hpp"
#include <PhHttpClient.hpp>
#include <PhProcess.hpp>
#include <PhRandom.hpp>
#include <PhSettingsServer.hpp>
#include <PhWav.hpp>
#include <algorithm>
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <vector>

namespace {
constexpr const char *kDefaultModel = "gpt-5.5";

// The setting first, the environment second. A key in the environment is how
// CI and headless runs supply one without a settings file to write to.
std::string openAiKey() {
  if (const auto *settings = PhSettingsServer::section<PhOpenAISettings>();
      settings && !settings->apiKey.empty())
    return settings->apiKey;
  const char *env = std::getenv("OPENAI_API_KEY");
  return env ? env : std::string{};
}

constexpr const char *kOpenAiUrl = "https://api.openai.com";

std::string apiBase() {
  if (const auto *settings = PhSettingsServer::section<PhOpenAISettings>();
      settings && !settings->baseUrl.empty())
    return settings->baseUrl;
  return kOpenAiUrl;
}

// OpenAI wants a key; a server of the same API on this machine may not.
bool missingKey(const std::string &key) {
  return key.empty() && apiBase() == kOpenAiUrl;
}

// A client for the API, with the key when there is one.
PhHttpClient apiClient(const std::string &key, int connectSeconds,
                       int readSeconds) {
  PhHttpClient client(apiBase());
  client.setConnectionTimeout(connectSeconds);
  client.setReadTimeout(readSeconds);
  if (!key.empty())
    client.setBearerToken(key);
  return client;
}

std::string configuredModel() {
  if (const auto *settings = PhSettingsServer::section<PhOpenAISettings>();
      settings && !settings->model.empty())
    return settings->model;
  return kDefaultModel;
}
constexpr const char *kEmbeddingModel = "text-embedding-3-small";

using Json = nlohmann::json;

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

  const Json initialize = {
      {"jsonrpc", "2.0"},
      {"id", 1},
      {"method", "initialize"},
      {"params",
       {{"clientInfo", {{"name", "PhantomStudio"}, {"version", "0"}}},
        {"protocolVersion", "2025-06-18"},
        {"capabilities", Json::object()}}}};
  const Json initialized = {{"jsonrpc", "2.0"},
                            {"method", "initialized"},
                            {"params", Json::object()}};
  const Json list = {{"jsonrpc", "2.0"},
                     {"id", 2},
                     {"method", "model/list"},
                     {"params", Json::object()}};

  proc.writeLine(initialize.dump());
  proc.writeLine(initialized.dump());
  proc.writeLine(list.dump());

  std::vector<std::string> models;
  std::string line;
  while (proc.readLine(line)) {
    const Json j = Json::parse(line, nullptr, false);
    if (j.is_discarded() || j.value("id", 0) != 2)
      continue;
    for (const auto &item :
         j.value("result", Json::object()).value("data", Json::array())) {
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
  const std::string key = openAiKey();
  if (missingKey(key))
    return {configuredModel()};

  PhHttpClient client = apiClient(key, 5, 20);
  const PhHttpClient::Response resp = client.get("/v1/models");
  if (!resp.ok())
    return {configuredModel()};

  const Json j = Json::parse(resp.body, nullptr, false);
  if (j.is_discarded())
    return {configuredModel()};

  std::vector<std::string> models;
  for (const auto &item : j.value("data", Json::array())) {
    const std::string id = item.value("id", std::string());
    if (!id.empty())
      models.push_back(id);
  }
  return uniqueSortedModels(std::move(models), configuredModel());
}

PhAiResponse PhOpenAIProvider::complete(const PhAiRequest &request) {
  PhAiResponse out;

  const std::string key = openAiKey();
  if (missingKey(key)) {
    out.errorMessage = "No OpenAI API key: set it in settings, or in the "
                       "OPENAI_API_KEY environment variable";
    return out;
  }

  const Json body = PhOpenAIProtocol::buildRequest(request, configuredModel());

  PhHttpClient client = apiClient(key, 10, 600);
  const PhHttpClient::Response resp =
      client.post("/v1/responses", body.dump(), "application/json");

  if (!resp.ok()) {
    out.errorMessage = "HTTP " + std::to_string(resp.status) +
                       (resp.body.empty() ? "" : ": " + resp.body);
    return out;
  }

  return PhOpenAIProtocol::readResponse(Json::parse(resp.body, nullptr, false));
}

std::vector<float> PhOpenAIProvider::embed(const std::string &text) {
  const std::string key = openAiKey();
  if (missingKey(key))
    return {};

  Json body;
  body["model"] = kEmbeddingModel;
  body["input"] = text;

  PhHttpClient client = apiClient(key, 10, 120);
  const PhHttpClient::Response resp =
      client.post("/v1/embeddings", body.dump(), "application/json");
  if (!resp.ok())
    return {};

  const Json j = Json::parse(resp.body, nullptr, false);
  if (j.is_discarded())
    return {};

  const Json &data = j.value("data", Json::array());
  if (!data.is_array() || data.empty())
    return {};
  const Json &vec = data[0].value("embedding", Json::array());
  if (!vec.is_array())
    return {};

  std::vector<float> out;
  out.reserve(vec.size());
  for (const auto &v : vec)
    out.push_back(v.get<float>());
  return out;
}

std::vector<std::string> PhOpenAIProvider::transcriptionModelNames() const {
  return {"gpt-4o-mini-transcribe", "gpt-4o-transcribe", "whisper-1"};
}

PhAiResponse
PhOpenAIProvider::transcribe(const PhAiTranscriptionRequest &request) {
  PhAiResponse out;
  const std::string key = openAiKey();
  if (missingKey(key)) {
    out.errorMessage = "No OpenAI API key: set it in settings, or in the "
                       "OPENAI_API_KEY environment variable";
    return out;
  }
  const auto form = PhOpenAIProtocol::buildTranscription(
      request, transcriptionModelNames().front(),
      "PhantomStudio" + PhRandom::randId());
  if (!form) {
    out.errorMessage = "nothing was recorded";
    return out;
  }
  PhHttpClient client = apiClient(key, 10, 120);
  const PhHttpClient::Response resp =
      client.post("/v1/audio/transcriptions", form->body, form->contentType);
  if (!resp.ok()) {
    out.errorMessage = "HTTP " + std::to_string(resp.status) +
                       (resp.body.empty() ? "" : ": " + resp.body);
    return out;
  }
  return PhOpenAIProtocol::readTranscription(
      Json::parse(resp.body, nullptr, false));
}

std::vector<std::string> PhOpenAIProvider::speechModelNames() const {
  return PhOpenAIProtocol::speechModels();
}

std::vector<PhAiVoice>
PhOpenAIProvider::speechVoices(const std::string &model) const {
  return PhOpenAIProtocol::speechVoices(model);
}

PhAiSpeechControls PhOpenAIProvider::speechControls() const {
  PhAiSpeechControls controls;
  controls.speed = true;
  controls.instructions = true; // not on the tts-1 models
  return controls;
}

PhAiResponse PhOpenAIProvider::synthesize(const PhAiSpeechRequest &request,
                                          const SpeechCallback &onAudio) {
  PhAiResponse out;
  const std::string key = openAiKey();
  if (missingKey(key)) {
    out.errorMessage = "No OpenAI API key: set it in settings, or in the "
                       "OPENAI_API_KEY environment variable";
    return out;
  }
  // The audio streams as it is made: each piece is handed on as it arrives.
  PhHttpClient client = apiClient(key, 10, 120);
  PhPcm16Decoder decoder;
  std::vector<float> samples;
  std::string error;
  const int status = client.postStream(
      "/v1/audio/speech", PhOpenAIProtocol::buildSpeech(request).dump(),
      "application/json",
      [&](const char *data, size_t size) {
        samples.clear();
        decoder.push(data, size, samples);
        return samples.empty() || !onAudio ||
               onAudio(samples, PhOpenAIProtocol::kSpeechSampleRate);
      },
      {}, &error);
  if (status < 200 || status >= 300) {
    out.errorMessage =
        status == 0
            ? "cannot reach " + apiBase()
            : "HTTP " + std::to_string(status) +
                  (error.empty() ? std::string()
                                 : ": " + PhOpenAIProtocol::readError(error));
    return out;
  }
  out.ok = true;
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
