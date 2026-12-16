#include "PhClaudeProvider.hpp"

#include <ai/PhAgentAttachment.hpp>
#include <network/PhHttpClient.hpp>
#include <os/PhEnvironment.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhClaudeCodeAgent.hpp"
#include "PhClaudeCodeSignIn.hpp"
#include "PhClaudeSettings.hpp"

#include <string>
#include <vector>

namespace {
constexpr const char *kDefaultModel = "claude-opus-5";
constexpr const char *kAnthropicVersion = "2023-06-01";
constexpr const char *kFallbackBeta = "server-side-fallback-2026-07-01";
constexpr int kDefaultMaxTokens = 16000;

// Offered when the Models API cannot be asked (no key, no network).
const std::vector<std::string> kKnownModels = {
    "claude-fable-5-1", "claude-fable-5",    "claude-opus-5",
    "claude-opus-4-8",  "claude-opus-4-7",   "claude-opus-4-6",
    "claude-sonnet-5",  "claude-sonnet-4-6", "claude-haiku-4-5"};

// The setting first, the environment second. A key in the environment is how
// CI and headless runs supply one without a settings file to write to.
std::string resolveApiKey() {
  if (const auto *settings = PhSettingsServer::section<PhClaudeSettings>();
      settings && !settings->apiKey.empty())
    return settings->apiKey;
  return PhEnvironment::get("ANTHROPIC_API_KEY").value_or("");
}

std::string configuredModel() {
  if (const auto *settings = PhSettingsServer::section<PhClaudeSettings>();
      settings && !settings->model.empty())
    return settings->model;
  return kDefaultModel;
}

using Json = PhArchive;

// Translate the provider-neutral history into Anthropic's messages array,
// grouping consecutive tool results into one user message of tool_result
// blocks, and expanding assistant tool calls into tool_use blocks.
Json buildMessages(const PhAiRequest &request, std::string &system) {
  Json messages = Json::array();
  Json pendingToolResults = Json::array();

  auto flush = [&] {
    if (!pendingToolResults.empty()) {
      messages.push(
          Json::object({{"role", "user"}, {"content", pendingToolResults}}));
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
      Json content = m.content;
      if (!m.images.empty()) {
        // What the tool drew, so the model sees it rather than reads base64.
        content = Json::array();
        if (!m.content.empty())
          content.push(Json::object({{"type", "text"}, {"text", m.content}}));
        for (const auto &img : m.images)
          content.push(Json::object(
              {{"type", "image"},
               {"source", Json::object({{"type", "base64"},
                                        {"media_type", img.mimeType},
                                        {"data", img.base64}})}}));
      }
      pendingToolResults.push(Json::object({{"type", "tool_result"},
                                            {"tool_use_id", m.toolCallId},
                                            {"content", content}}));
      continue;
    }

    flush();

    if (m.role == PhAiRole::Assistant && m.providerContent.isArray() &&
        !m.providerContent.empty()) {
      // As Claude sent it: thinking blocks must come back unchanged.
      messages.push(Json::object(
          {{"role", "assistant"}, {"content", m.providerContent}}));
    } else if (m.role == PhAiRole::Assistant && m.toolCalls.isArray() &&
               !m.toolCalls.empty()) {
      Json content = Json::array();
      if (!m.content.empty())
        content.push(Json::object({{"type", "text"}, {"text", m.content}}));
      for (const auto &call : m.toolCalls.elements())
        content.push(
            Json::object({{"type", "tool_use"},
                          {"id", call.value("id", std::string())},
                          {"name", call.value("name", std::string())},
                          {"input", call.value("arguments", Json::object())}}));
      messages.push(
          Json::object({{"role", "assistant"}, {"content", content}}));
    } else if (!m.images.empty() || !m.documents.empty()) {
      const char *role = m.role == PhAiRole::Assistant ? "assistant" : "user";
      Json content = Json::array();
      // Documents first: the API reads a PDF ahead of the text that asks
      // about it.
      for (const auto &doc : m.documents)
        content.push(
            Json::object({{"type", "document"},
                          {"title", doc.name},
                          {"source", Json::object({{"type", "base64"},
                                                   {"media_type", doc.mimeType},
                                                   {"data", doc.base64}})}}));
      for (const auto &img : m.images)
        content.push(
            Json::object({{"type", "image"},
                          {"source", Json::object({{"type", "base64"},
                                                   {"media_type", img.mimeType},
                                                   {"data", img.base64}})}}));
      if (!m.content.empty())
        content.push(Json::object({{"type", "text"}, {"text", m.content}}));
      messages.push(Json::object({{"role", role}, {"content", content}}));
    } else {
      const char *role = m.role == PhAiRole::Assistant ? "assistant" : "user";
      messages.push(Json::object({{"role", role}, {"content", m.content}}));
    }
  }

  flush();
  return messages;
}

// The last thing the person said, as one Claude Code turn: its text, and its
// pictures as pictures (what a Vision node asks about).
PhAgentTurn lastUserTurn(const PhAiRequest &request) {
  PhAgentTurn turn;
  for (auto it = request.messages.rbegin(); it != request.messages.rend();
       ++it) {
    if (it->role != PhAiRole::User)
      continue;
    turn.message = it->content;
    for (size_t i = 0; i < it->images.size(); ++i) {
      PhAgentAttachment picture;
      picture.kind = PhAgentAttachment::Kind::Image;
      picture.name = "image" + std::to_string(i + 1);
      picture.mimeType = it->images[i].mimeType;
      picture.base64 = it->images[i].base64;
      turn.attachments.push_back(std::move(picture));
    }
    break;
  }
  return turn;
}

} // namespace

std::string PhClaudeProvider::defaultModel() const { return configuredModel(); }

std::vector<std::string> PhClaudeProvider::modelNames() const {
  // What this key can use, as the API says; the known list when it cannot say.
  const std::string key = resolveApiKey();
  if (key.empty())
    return kKnownModels;

  PhHttpClient client("https://api.anthropic.com");
  client.setConnectionTimeout(5);
  client.setReadTimeout(10);
  std::vector<std::string> models;
  std::string after;
  do {
    const PhHttpClient::Response resp = client.get(
        "/v1/models?limit=1000" + (after.empty() ? "" : "&after_id=" + after),
        {{"x-api-key", key}, {"anthropic-version", kAnthropicVersion}});
    const Json page = resp.status == 200 ? Json::fromJson(resp.body) : Json();
    if (!page.isObject())
      return kKnownModels;
    for (const auto &model : page["data"].elements())
      models.push_back(model.value("id", std::string()));
    after = page.value("has_more", false) ? page.value("last_id", std::string())
                                          : std::string();
  } while (!after.empty());
  return models.empty() ? kKnownModels : models;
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
  body["max_tokens"] =
      request.maxTokens > 0 ? request.maxTokens : kDefaultMaxTokens;
  // Current models reject sampling parameters. 1.0 is the API's own default,
  // so leaving it out asks for nothing different.
  if (request.temperature != 1.0f)
    body["temperature"] = request.temperature;
  // If a safety classifier declines, the API answers with another model
  // instead of an empty turn.
  body["fallbacks"] = "default";
  body["messages"] = buildMessages(request, system);
  if (!system.empty())
    body["system"] = system;
  if (request.schema.isObject())
    body["output_config"] =
        Json::object({{"format", Json::object({{"type", "json_schema"},
                                               {"schema", request.schema}})}});

  if (!request.tools.empty()) {
    Json tools = Json::array();
    for (const auto &spec : request.tools)
      tools.push(Json::object(
          {{"name", spec.name},
           {"description", spec.description},
           {"input_schema", spec.inputSchema.isObject()
                                ? spec.inputSchema
                                : Json::object({{"type", "object"}})}}));
    body["tools"] = tools;
  }

  PhHttpClient client("https://api.anthropic.com");
  client.setConnectionTimeout(10);
  client.setReadTimeout(600);
  phAiHttpDefaults(client, request.stop);
  const PhHttpClient::Response resp =
      client.post("/v1/messages", body.toJson(), "application/json",
                  {{"x-api-key", key},
                   {"anthropic-version", kAnthropicVersion},
                   {"anthropic-beta", kFallbackBeta}});

  if (resp.status != 200) {
    out.errorMessage = "HTTP " + std::to_string(resp.status) +
                       (resp.body.empty() ? "" : ": " + resp.body);
    return out;
  }

  bool ok = false;
  const Json j = Json::fromJson(resp.body, &ok);
  if (!ok) {
    out.errorMessage = "invalid response body";
    return out;
  }

  if (j.value("stop_reason", std::string()) == "refusal") {
    const Json details = j.value("stop_details", Json::object());
    out.errorMessage = "Claude declined the request" +
                       (details.value("explanation", Json()).isString()
                            ? ": " + details["explanation"].asString()
                            : std::string());
    return out;
  }

  std::string text;
  Json toolCalls = Json::array();
  for (const auto &block : j["content"].elements()) {
    const std::string type = block.value("type", std::string());
    if (type == "text")
      text += block.value("text", std::string());
    else if (type == "tool_use")
      toolCalls.push(
          Json::object({{"id", block.value("id", std::string())},
                        {"name", block.value("name", std::string())},
                        {"arguments", block.value("input", Json::object())}}));
  }

  out.ok = true;
  out.message.role = PhAiRole::Assistant;
  out.message.content = text;
  out.message.providerContent = j.value("content", Json::array());
  if (!toolCalls.empty())
    out.message.toolCalls = toolCalls;
  if (j.has("usage")) {
    out.promptTokens = j["usage"].value("input_tokens", 0);
    out.completionTokens = j["usage"].value("output_tokens", 0);
  }
  return out;
}

// Empty passes no --model, so Claude Code uses the model its user chose.
std::string PhClaudeCodeProvider::defaultModel() const { return {}; }

// Claude Code's aliases, each resolving to the latest model of its family.
std::vector<std::string> PhClaudeCodeProvider::modelNames() const {
  return {"fable", "opus", "sonnet", "haiku"};
}

PhClaudeCodeProvider::PhClaudeCodeProvider()
    : _signIn(
          std::make_shared<PhClaudeCodeSignIn>(PhClaudeCodeAgent::kProgram)) {}

PhClaudeCodeProvider::~PhClaudeCodeProvider() { _signIn->cancel(); }

std::unique_ptr<PhAgentBackend>
PhClaudeCodeProvider::createAgent(const PhAgentEnvironment &environment) {
  auto agent = std::make_unique<PhClaudeCodeAgent>();
  agent->setMcpServer(environment.mcp);
  agent->setWorkingDirectory(environment.workingDirectory);
  return agent;
}

std::shared_ptr<PhAiSignIn> PhClaudeCodeProvider::signIn() const {
  return _signIn;
}

PhAiResponse PhClaudeCodeProvider::complete(const PhAiRequest &request) {
  return complete(request, {});
}

PhAiResponse PhClaudeCodeProvider::complete(const PhAiRequest &request,
                                            const TokenCallback &onToken) {
  PhClaudeCodeAgent agent;
  agent.setModel(request.model);
  return agent.completeTurn(lastUserTurn(request), onToken);
}
