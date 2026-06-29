#include "PhGeminiProvider.hpp"
#include <PhCliAgent.hpp>
#include <PhHttpClient.hpp>
#include <PhProcess.hpp>
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <vector>

namespace {
constexpr const char *kDefaultModel = "gemini-3.5-flash";

using Json = nlohmann::json;

const char *geminiKey() {
  if (const char *key = std::getenv("GEMINI_API_KEY"); key && *key)
    return key;
  return std::getenv("GOOGLE_API_KEY");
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

std::string trim(std::string text) {
  while (!text.empty() && (text.back() == '\r' || text.back() == '\n' ||
                           text.back() == ' ' || text.back() == '\t'))
    text.pop_back();
  size_t start = 0;
  while (start < text.size() && (text[start] == ' ' || text[start] == '\t'))
    ++start;
  if (start > 0)
    text.erase(0, start);
  return text;
}

std::vector<std::string> readAntigravityModels(const std::string &program) {
  PhProcess proc;
  if (!proc.start(program.empty() ? "agy" : program, {"models"}))
    return {};
  proc.closeStdin();

  std::vector<std::string> models;
  std::string line;
  while (proc.readLine(line)) {
    line = trim(std::move(line));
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

  const char *key = geminiKey();
  if (!key || !*key) {
    out.errorMessage = "GEMINI_API_KEY or GOOGLE_API_KEY not set";
    return out;
  }

  Json input = Json::array();
  std::string previousInteractionId;
  const bool hasFunctionResults =
      appendFunctionResults(request, input, previousInteractionId);

  Json body;
  body["model"] = request.model.empty() ? kDefaultModel : request.model;
  body["input"] = hasFunctionResults ? input : textInputFromHistory(request);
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
