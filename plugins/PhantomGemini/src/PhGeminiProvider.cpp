#include "PhGeminiProvider.hpp"
#include "PhAntigravityAgent.hpp"
#include "PhGeminiProtocol.hpp"
#include "PhGeminiSettings.hpp"
#include <PhHttpClient.hpp>
#include <PhProcess.hpp>
#include <PhSettingsServer.hpp>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <nlohmann/json.hpp>
#include <vector>

namespace {
constexpr const char *kDefaultModel = "gemini-3.8-flash";
constexpr const char *kEmbeddingModel = "gemini-embedding-2";

using Json = nlohmann::json;

// The setting first, the environment second. A key in the environment is how
// CI and headless runs supply one without a settings file to write to.
std::string geminiKey() {
  if (const auto *settings = PhSettingsServer::section<PhGeminiSettings>();
      settings && !settings->apiKey.empty())
    return settings->apiKey;
  if (const char *key = std::getenv("GEMINI_API_KEY"); key && *key)
    return key;
  const char *fallback = std::getenv("GOOGLE_API_KEY");
  return fallback ? fallback : std::string{};
}

std::string geminiModel(const char *whenUnset) {
  if (const auto *settings = PhSettingsServer::section<PhGeminiSettings>();
      settings && !settings->model.empty())
    return settings->model;
  return whenUnset;
}

std::vector<std::string> readAntigravityModels() {
  PhProcess proc;
  if (!proc.start(PhAntigravityAgent::kProgram, {"models"}))
    return {};
  proc.closeStdin();

  std::vector<std::string> models;
  std::string line;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(15);
  while (std::chrono::steady_clock::now() < deadline) {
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
  return geminiModel(kDefaultModel);
}

std::vector<std::string> PhGeminiProvider::modelNames() const {
  return {defaultModel(), "gemini-3.7-flash", "gemini-3.1-pro-preview",
          "gemini-3.5-flash-lite"};
}

PhAiResponse PhGeminiProvider::complete(const PhAiRequest &request) {
  PhAiResponse out;

  const std::string key = geminiKey();
  if (key.empty()) {
    out.errorMessage = "No Google AI API key: set it in settings, or in the "
                       "GEMINI_API_KEY / GOOGLE_API_KEY environment variables";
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
  const PhHttpClient::Response resp =
      client.post("/v1beta/interactions", body.dump(), "application/json",
                  {{"x-goog-api-key", key}});

  if (!resp.ok()) {
    out.errorMessage = "HTTP " + std::to_string(resp.status) +
                       (resp.body.empty() ? "" : ": " + resp.body);
    return out;
  }

  return PhGeminiProtocol::readResponse(Json::parse(resp.body, nullptr, false));
}

std::vector<float> PhGeminiProvider::embed(const std::string &text) {
  const std::string key = geminiKey();
  if (key.empty())
    return {};

  Json body;
  body["content"] = {{"parts", Json::array({{{"text", text}}})}};

  PhHttpClient client("https://generativelanguage.googleapis.com");
  client.setConnectionTimeout(10);
  client.setReadTimeout(120);
  const PhHttpClient::Response resp = client.post(
      std::string("/v1beta/models/") + kEmbeddingModel + ":embedContent",
      body.dump(), "application/json", {{"x-goog-api-key", key}});
  if (!resp.ok())
    return {};

  const Json j = Json::parse(resp.body, nullptr, false);
  if (!j.is_object() || !j.contains("embedding") || !j["embedding"].is_object())
    return {};

  const Json &values =
      j.value("embedding", Json::object()).value("values", Json::array());
  if (!values.is_array())
    return {};

  std::vector<float> out;
  out.reserve(values.size());
  for (const auto &v : values) {
    if (!v.is_number())
      return {};
    out.push_back(v.get<float>());
  }
  return out;
}

PhAiResponse
PhGeminiProvider::transcribe(const PhAiTranscriptionRequest &request) {
  PhAiResponse out;
  const std::string key = geminiKey();
  if (key.empty()) {
    out.errorMessage = "No Google AI API key: set it in settings, or in the "
                       "GEMINI_API_KEY / GOOGLE_API_KEY environment variables";
    return out;
  }
  const auto [path, body] =
      PhGeminiProtocol::buildTranscription(request, defaultModel());
  PhHttpClient client("https://generativelanguage.googleapis.com");
  client.setConnectionTimeout(10);
  client.setReadTimeout(120);
  const PhHttpClient::Response resp = client.post(
      path, body.dump(), "application/json", {{"x-goog-api-key", key}});
  if (!resp.ok()) {
    out.errorMessage = "HTTP " + std::to_string(resp.status) +
                       (resp.body.empty() ? "" : ": " + resp.body);
    return out;
  }
  return PhGeminiProtocol::readTranscription(
      Json::parse(resp.body, nullptr, false));
}

std::vector<std::string> PhGeminiProvider::speechModelNames() const {
  return PhGeminiProtocol::speechModels();
}

std::vector<PhAiVoice>
PhGeminiProvider::speechVoices(const std::string &) const {
  return PhGeminiProtocol::speechVoices();
}

PhAiSpeechControls PhGeminiProvider::speechControls() const {
  PhAiSpeechControls controls;
  controls.instructions = true;
  return controls;
}

PhAiResponse PhGeminiProvider::synthesize(const PhAiSpeechRequest &request,
                                          const SpeechCallback &onAudio) {
  PhAiResponse out;
  const std::string key = geminiKey();
  if (key.empty()) {
    out.errorMessage = "No Google AI API key: set it in settings, or in the "
                       "GEMINI_API_KEY / GOOGLE_API_KEY environment variables";
    return out;
  }
  PhHttpClient client("https://generativelanguage.googleapis.com");
  client.setConnectionTimeout(10);
  client.setReadTimeout(120);
  const PhHttpClient::Response resp = client.post(
      "/v1beta/interactions", PhGeminiProtocol::buildSpeech(request).dump(),
      "application/json", {{"x-goog-api-key", key}});
  if (!resp.ok()) {
    out.errorMessage = "HTTP " + std::to_string(resp.status) +
                       (resp.body.empty() ? "" : ": " + resp.body);
    return out;
  }
  std::vector<float> samples;
  int sampleRate = 0;
  if (!PhGeminiProtocol::readSpeech(Json::parse(resp.body, nullptr, false),
                                    samples, sampleRate, out.errorMessage))
    return out;
  out.ok = true;
  if (onAudio && !samples.empty())
    onAudio(samples, sampleRate);
  return out;
}

std::string PhAntigravityProvider::defaultModel() const { return {}; }

std::vector<std::string> PhAntigravityProvider::modelNames() const {
  std::vector<std::string> models = readAntigravityModels();
  return models.empty() ? std::vector<std::string>{"gemini-3.8-flash-medium"}
                        : std::move(models);
}

PhAiResponse PhAntigravityProvider::complete(const PhAiRequest &request) {
  return complete(request, {});
}

PhAiResponse PhAntigravityProvider::complete(const PhAiRequest &request,
                                             const TokenCallback &onToken) {
  PhAiResponse out;
  for (const auto &message : request.messages)
    if (!message.images.empty() || !message.documents.empty()) {
      out.errorMessage = "Antigravity CLI supports text input only; use Gemini "
                         "API for images and PDFs";
      return out;
    }
  PhAntigravityAgent agent;
  agent.setModel(request.model);
  std::string instructions;
  for (const auto &message : request.messages)
    if (message.role == PhAiRole::System)
      instructions += message.content + "\n";
  agent.setSystemPrompt(instructions);

  std::string prompt;
  for (const auto &message : request.messages) {
    if (message.role == PhAiRole::System)
      continue;
    if (!prompt.empty())
      prompt += "\n\n";
    prompt += std::string(phAiRoleName(message.role)) + ": " + message.content;
  }
  return agent.completeTurn({prompt, {}}, onToken);
}

std::unique_ptr<PhAgentBackend>
PhAntigravityProvider::createAgent(const PhAgentEnvironment &environment) {
  auto agent = std::make_unique<PhAntigravityAgent>();
  agent->setMcpServer(environment.mcp);
  agent->setWorkingDirectory(environment.workingDirectory);
  return agent;
}
