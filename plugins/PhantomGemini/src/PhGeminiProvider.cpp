#include "PhGeminiProvider.hpp"
#include "PhGeminiSettings.hpp"
#include <PhCliAgent.hpp>
#include <PhHttpClient.hpp>
#include <PhProcess.hpp>
#include <PhSettingsServer.hpp>
#include <PhString.hpp>
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <vector>

namespace {
constexpr const char *kDefaultModel = "gemini-3.5-flash";
constexpr const char *kEmbeddingModel = "text-embedding-004";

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

Json buildTools(const PhAiRequest &request) {
  Json tools = Json::array();
  for (const auto &spec : request.tools) {
    tools.push_back({{"type", "function"},
                     {"name", spec.name},
                     {"description", spec.description},
                     {"parameters", spec.inputSchema.is_object()
                                        ? spec.inputSchema
                                        : Json{{"type", "object"}}}});
  }
  return tools;
}

std::string collectInstructions(const PhAiRequest &request) {
  std::string instructions;
  for (const auto &m : request.messages) {
    if (m.role != PhAiRole::System)
      continue;
    if (!instructions.empty())
      instructions += "\n";
    instructions += m.content;
  }
  return instructions;
}

Json textInputFromHistory(const PhAiRequest &request) {
  std::string text;
  for (const auto &m : request.messages) {
    if (m.role == PhAiRole::System || m.role == PhAiRole::Tool)
      continue;
    if (!text.empty())
      text += "\n\n";
    text += m.role == PhAiRole::Assistant ? "Assistant: " : "User: ";
    text += m.content;
  }
  return text;
}

bool appendFunctionResults(const PhAiRequest &request, Json &input,
                           std::string &previousInteractionId) {
  const PhAiMessage *assistant = nullptr;
  for (auto it = request.messages.rbegin(); it != request.messages.rend();
       ++it) {
    if (it->role == PhAiRole::Assistant && it->toolCalls.is_array() &&
        !it->toolCalls.empty()) {
      assistant = &*it;
      break;
    }
  }
  if (!assistant || !assistant->toolCalls.is_array())
    return false;

  for (const auto &call : assistant->toolCalls) {
    if (previousInteractionId.empty())
      previousInteractionId =
          call.value("gemini_interaction_id", std::string());
    const std::string id = call.value("id", std::string());
    const std::string name = call.value("name", std::string());
    for (const auto &m : request.messages) {
      if (m.role != PhAiRole::Tool || m.toolCallId != id)
        continue;
      input.push_back(
          {{"type", "function_result"},
           {"name", name},
           {"call_id", id},
           {"result", Json::array({{{"type", "text"}, {"text", m.content}}})}});
    }
  }
  return !input.empty() && !previousInteractionId.empty();
}

void readInteraction(const Json &j, std::string &text, Json &toolCalls) {
  const std::string interactionId = j.value("id", std::string());
  for (const auto &step : j.value("steps", Json::array())) {
    const std::string type = step.value("type", std::string());
    if (type == "function_call") {
      Json args = step.value("arguments", Json::object());
      if (!args.is_object())
        args = Json::object();
      toolCalls.push_back({{"id", step.value("id", std::string())},
                           {"name", step.value("name", std::string())},
                           {"arguments", args},
                           {"gemini_interaction_id", interactionId}});
    } else if (type == "model_output") {
      for (const auto &part : step.value("content", Json::array()))
        if (part.value("type", std::string()) == "text")
          text += part.value("text", std::string());
    }
  }
}

std::string lastUserText(const PhAiRequest &request) {
  for (auto it = request.messages.rbegin(); it != request.messages.rend(); ++it)
    if (it->role == PhAiRole::User)
      return it->content;
  return {};
}

bool hasImages(const PhAiRequest &request) {
  for (const auto &m : request.messages)
    if (!m.images.empty())
      return true;
  return false;
}

// Multimodal input: a content-parts array combining the history text with image
// parts. The Interactions API represents content as typed parts (see
// function_result / model_output); the image part shape mirrors Gemini's
// inline_data. NOTE: unverified against a live vision call — adjust the image
// part keys if the API rejects it.
Json buildMultimodalInput(const PhAiRequest &request) {
  Json parts = Json::array();
  parts.push_back({{"type", "text"}, {"text", textInputFromHistory(request)}});
  for (const auto &m : request.messages)
    for (const auto &img : m.images)
      parts.push_back({{"type", "image"},
                       {"mime_type", img.mimeType},
                       {"data", img.base64}});
  return parts;
}

std::vector<std::string> readAntigravityModels(const std::string &program) {
  PhProcess proc;
  if (!proc.start(program.empty() ? "agy" : program, {"models"}))
    return {};
  proc.closeStdin();

  std::vector<std::string> models;
  std::string line;
  while (proc.readLine(line)) {
    line = std::string(PhString::trim(line));
    if (!line.empty())
      models.push_back(line);
  }
  const int exitCode = proc.wait();
  return exitCode == 0 ? models : std::vector<std::string>{};
}
} // namespace

std::string PhGeminiProvider::defaultModel() const { return kDefaultModel; }

std::vector<std::string> PhGeminiProvider::modelNames() const {
  return {kDefaultModel};
}

PhAiResponse PhGeminiProvider::complete(const PhAiRequest &request) {
  PhAiResponse out;

  const std::string key = geminiKey();
  if (key.empty()) {
    out.errorMessage = "No Google AI API key: set it in settings, or in the "
                       "GEMINI_API_KEY / GOOGLE_API_KEY environment variables";
    return out;
  }

  Json input = Json::array();
  std::string previousInteractionId;
  const bool hasFunctionResults =
      appendFunctionResults(request, input, previousInteractionId);

  Json body;
  body["model"] = request.model.empty() ? kDefaultModel : request.model;
  body["input"] = hasFunctionResults   ? input
                  : hasImages(request) ? buildMultimodalInput(request)
                                       : textInputFromHistory(request);
  if (hasFunctionResults)
    body["previous_interaction_id"] = previousInteractionId;

  const std::string instructions = collectInstructions(request);
  if (!instructions.empty())
    body["system_instruction"] = instructions;
  if (!request.tools.empty())
    body["tools"] = buildTools(request);
  Json generationConfig;
  generationConfig["temperature"] = request.temperature;
  if (request.maxTokens > 0)
    generationConfig["max_output_tokens"] = request.maxTokens;
  body["generation_config"] = generationConfig;

  PhHttpClient client("https://generativelanguage.googleapis.com");
  client.setConnectionTimeout(10);
  client.setReadTimeout(120);
  const PhHttpClient::Response resp =
      client.post("/v1beta/interactions", body.dump(), "application/json",
                  {{"x-goog-api-key", key}});

  if (!resp.ok()) {
    out.errorMessage = "HTTP " + std::to_string(resp.status) +
                       (resp.body.empty() ? "" : ": " + resp.body);
    return out;
  }

  const Json j = Json::parse(resp.body, nullptr, false);
  if (j.is_discarded()) {
    out.errorMessage = "invalid response body";
    return out;
  }

  std::string text;
  Json toolCalls = Json::array();
  readInteraction(j, text, toolCalls);

  out.ok = true;
  out.message.role = PhAiRole::Assistant;
  out.message.content = text;
  if (!toolCalls.empty())
    out.message.toolCalls = toolCalls;
  if (j.contains("usage")) {
    out.promptTokens = j["usage"].value("total_input_tokens", 0);
    out.completionTokens = j["usage"].value("total_output_tokens", 0);
  }
  return out;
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
  if (j.is_discarded())
    return {};

  const Json &values =
      j.value("embedding", Json::object()).value("values", Json::array());
  if (!values.is_array())
    return {};

  std::vector<float> out;
  out.reserve(values.size());
  for (const auto &v : values)
    out.push_back(v.get<float>());
  return out;
}

std::string PhAntigravityProvider::defaultModel() const { return {}; }

std::vector<std::string> PhAntigravityProvider::modelNames() const {
  std::vector<std::string> models = readAntigravityModels(cliConfig().program);
  return models.empty() ? std::vector<std::string>{"Gemini 3.5 Flash (Medium)"}
                        : std::move(models);
}

PhCliAgentConfig PhAntigravityProvider::cliConfig() const {
  PhCliAgentConfig config;
  config.program = "agy";
  config.protocol = PhCliAgentConfig::Protocol::AntigravityPrint;
  config.authMode = PhCliAgentConfig::AuthMode::None;
  return config;
}

PhAiResponse PhAntigravityProvider::complete(const PhAiRequest &request) {
  PhAiResponse out;
  PhCliAgent agent;
  agent.setConfig(cliConfig());
  agent.setModel(request.model);

  std::string responseText;
  std::string errorText;
  agent.runTurn(lastUserText(request), [&](const PhAgentEvent &event) {
    if (event.type == PhAgentEvent::Type::AssistantText)
      responseText += event.text;
    else if (event.type == PhAgentEvent::Type::Error)
      errorText = event.text;
  });

  if (!errorText.empty()) {
    out.errorMessage = errorText;
    return out;
  }

  out.ok = true;
  out.message.role = PhAiRole::Assistant;
  out.message.content = responseText;
  return out;
}
