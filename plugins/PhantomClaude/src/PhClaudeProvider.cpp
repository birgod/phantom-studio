#include "PhClaudeProvider.hpp"
#include "PhClaudeSettings.hpp"
#include <PhCliAgent.hpp>
#include <PhHttpClient.hpp>
#include <PhSettingsServer.hpp>
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {
constexpr const char *kDefaultModel = "claude-sonnet-4-6";
constexpr const char *kAnthropicVersion = "2023-06-01";

// The setting first, the environment second. A key in the environment is how
// CI and headless runs supply one without a settings file to write to.
std::string resolveApiKey() {
  if (const auto *settings = PhSettingsServer::section<PhClaudeSettings>();
      settings && !settings->apiKey.empty())
    return settings->apiKey;
  const char *env = std::getenv("ANTHROPIC_API_KEY");
  return env ? env : std::string{};
}

std::string configuredModel() {
  if (const auto *settings = PhSettingsServer::section<PhClaudeSettings>();
      settings && !settings->model.empty())
    return settings->model;
  return kDefaultModel;
}

using Json = nlohmann::json;

// Translate the provider-neutral history into Anthropic's messages array,
// grouping consecutive tool results into one user message of tool_result
// blocks, and expanding assistant tool calls into tool_use blocks.
Json buildMessages(const PhAiRequest &request, std::string &system) {
  Json messages = Json::array();
  Json pendingToolResults = Json::array();

  auto flush = [&] {
    if (!pendingToolResults.empty()) {
      messages.push_back({{"role", "user"}, {"content", pendingToolResults}});
      pendingToolResults = Json::array();
    }
  };

  for (const auto &m : request.messages) {
    if (m.role == PhAiRole::System) {
      if (!system.empty())
        system += "\n";
      system += m.content;
      continue;
    }
    if (m.role == PhAiRole::Tool) {
      pendingToolResults.push_back({{"type", "tool_result"},
                                    {"tool_use_id", m.toolCallId},
                                    {"content", m.content}});
      continue;
    }

    flush();

    if (m.role == PhAiRole::Assistant && m.toolCalls.is_array() &&
        !m.toolCalls.empty()) {
      Json content = Json::array();
      if (!m.content.empty())
        content.push_back({{"type", "text"}, {"text", m.content}});
      for (const auto &call : m.toolCalls)
        content.push_back({{"type", "tool_use"},
                           {"id", call.value("id", std::string())},
                           {"name", call.value("name", std::string())},
                           {"input", call.value("arguments", Json::object())}});
      messages.push_back({{"role", "assistant"}, {"content", content}});
    } else if (!m.images.empty()) {
      const char *role = m.role == PhAiRole::Assistant ? "assistant" : "user";
      Json content = Json::array();
      for (const auto &img : m.images)
        content.push_back({{"type", "image"},
                           {"source",
                            {{"type", "base64"},
                             {"media_type", img.mimeType},
                             {"data", img.base64}}}});
      if (!m.content.empty())
        content.push_back({{"type", "text"}, {"text", m.content}});
      messages.push_back({{"role", role}, {"content", content}});
    } else {
      const char *role = m.role == PhAiRole::Assistant ? "assistant" : "user";
      messages.push_back({{"role", role}, {"content", m.content}});
    }
  }

  flush();
  return messages;
}

std::string lastUserText(const PhAiRequest &request) {
  for (auto it = request.messages.rbegin(); it != request.messages.rend(); ++it)
    if (it->role == PhAiRole::User)
      return it->content;
  return {};
}

} // namespace

std::string PhClaudeProvider::defaultModel() const { return configuredModel(); }

std::vector<std::string> PhClaudeProvider::modelNames() const {
  return {kDefaultModel};
}

PhAiResponse PhClaudeProvider::complete(const PhAiRequest &request) {
  PhAiResponse out;

  const std::string key = resolveApiKey();
  if (key.empty()) {
    out.errorMessage = "No Claude API key: set it in settings, or in the "
                       "ANTHROPIC_API_KEY environment variable";
    return out;
  }

  std::string system;
  Json body;
  body["model"] = request.model.empty() ? configuredModel() : request.model;
  body["max_tokens"] = request.maxTokens > 0 ? request.maxTokens : 1024;
  body["temperature"] = request.temperature;
  body["messages"] = buildMessages(request, system);
  if (!system.empty())
    body["system"] = system;

  if (!request.tools.empty()) {
    Json tools = Json::array();
    for (const auto &spec : request.tools)
      tools.push_back({{"name", spec.name},
                       {"description", spec.description},
                       {"input_schema", spec.inputSchema.is_object()
                                            ? spec.inputSchema
                                            : Json{{"type", "object"}}}});
    body["tools"] = tools;
  }

  PhHttpClient client("https://api.anthropic.com");
  client.setConnectionTimeout(10);
  client.setReadTimeout(120);
  const PhHttpClient::Response resp = client.post(
      "/v1/messages", body.dump(), "application/json",
      {{"x-api-key", key}, {"anthropic-version", kAnthropicVersion}});

  if (resp.status != 200) {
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
  if (j.contains("content") && j["content"].is_array())
    for (const auto &block : j["content"]) {
      const std::string type = block.value("type", std::string());
      if (type == "text")
        text += block.value("text", std::string());
      else if (type == "tool_use")
        toolCalls.push_back(
            {{"id", block.value("id", std::string())},
             {"name", block.value("name", std::string())},
             {"arguments", block.value("input", Json::object())}});
    }

  out.ok = true;
  out.message.role = PhAiRole::Assistant;
  out.message.content = text;
  if (!toolCalls.empty())
    out.message.toolCalls = toolCalls;
  if (j.contains("usage")) {
    out.promptTokens = j["usage"].value("input_tokens", 0);
    out.completionTokens = j["usage"].value("output_tokens", 0);
  }
  return out;
}

std::string PhClaudeCodeProvider::defaultModel() const { return "sonnet"; }

std::vector<std::string> PhClaudeCodeProvider::modelNames() const {
  return {"sonnet", "opus", "haiku", "fable"};
}

PhCliAgentConfig PhClaudeCodeProvider::cliConfig() const {
  PhCliAgentConfig config;
  config.program = "claude";
  config.protocol = PhCliAgentConfig::Protocol::ClaudeStreamJson;
  config.authMode = PhCliAgentConfig::AuthMode::ClaudeCode;
  config.useApiKey = false;
  return config;
}

PhAiResponse PhClaudeCodeProvider::complete(const PhAiRequest &request) {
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
