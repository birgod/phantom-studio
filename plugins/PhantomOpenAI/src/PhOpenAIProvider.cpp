#include "PhOpenAIProvider.hpp"
#include <PhCliAgent.hpp>
#include <PhHttpClient.hpp>
#include <cstdlib>
#include <nlohmann/json.hpp>

namespace {
constexpr const char *kDefaultModel = "gpt-5.5";

using Json = nlohmann::json;

std::string roleName(PhAiRole role) {
  if (role == PhAiRole::Assistant)
    return "assistant";
  if (role == PhAiRole::System)
    return "developer";
  return "user";
}

Json toolArguments(const Json &call) {
  Json args = call.value("arguments", Json::object());
  return args.is_object() ? args : Json::object();
}

Json buildInput(const PhAiRequest &request, std::string &instructions) {
  Json input = Json::array();

  for (const auto &m : request.messages) {
    if (m.role == PhAiRole::System) {
      if (!instructions.empty())
        instructions += "\n";
      instructions += m.content;
      continue;
    }

    if (m.role == PhAiRole::Tool) {
      input.push_back({{"type", "function_call_output"},
                       {"call_id", m.toolCallId},
                       {"output", m.content}});
      continue;
    }

    if (m.role == PhAiRole::Assistant && m.toolCalls.is_array()) {
      if (!m.content.empty())
        input.push_back({{"role", "assistant"}, {"content", m.content}});
      if (!m.toolCalls.empty() &&
          m.toolCalls.front().contains("openai_replay_items")) {
        for (const auto &item : m.toolCalls.front()["openai_replay_items"])
          input.push_back(item);
        continue;
      }
      for (const auto &call : m.toolCalls) {
        input.push_back({{"type", "function_call"},
                         {"call_id", call.value("id", std::string())},
                         {"name", call.value("name", std::string())},
                         {"arguments", toolArguments(call).dump()},
                         {"status", "completed"}});
      }
      continue;
    }

    input.push_back({{"role", roleName(m.role)}, {"content", m.content}});
  }

  return input;
}

Json buildTools(const PhAiRequest &request) {
  Json tools = Json::array();
  for (const auto &spec : request.tools) {
    tools.push_back({{"type", "function"},
                     {"name", spec.name},
                     {"description", spec.description},
                     {"parameters", spec.inputSchema.is_object()
                                        ? spec.inputSchema
                                        : Json{{"type", "object"}}},
                     {"strict", false}});
  }
  return tools;
}

void readOutput(const Json &response, std::string &text, Json &toolCalls) {
  Json replayItems = Json::array();
  for (const auto &item : response.value("output", Json::array())) {
    const std::string type = item.value("type", std::string());
    if (type == "message") {
      for (const auto &content : item.value("content", Json::array())) {
        if (content.value("type", std::string()) == "output_text")
          text += content.value("text", std::string());
      }
    } else if (type == "function_call") {
      replayItems.push_back(item);
      Json args = Json::parse(item.value("arguments", "{}"), nullptr, false);
      if (args.is_discarded())
        args = Json::object();
      toolCalls.push_back({{"id", item.value("call_id", std::string())},
                           {"name", item.value("name", std::string())},
                           {"arguments", args}});
    } else {
      replayItems.push_back(item);
    }
  }
  if (!toolCalls.empty() && !replayItems.empty())
    toolCalls.front()["openai_replay_items"] = std::move(replayItems);
}

std::string lastUserText(const PhAiRequest &request) {
  for (auto it = request.messages.rbegin(); it != request.messages.rend(); ++it)
    if (it->role == PhAiRole::User)
      return it->content;
  return {};
}
} // namespace

PhAiResponse PhOpenAIProvider::complete(const PhAiRequest &request) {
  PhAiResponse out;

  const char *key = std::getenv("OPENAI_API_KEY");
  if (!key || !*key) {
    out.errorMessage = "OPENAI_API_KEY not set";
    return out;
  }

  std::string instructions;
  Json body;
  body["model"] = request.model.empty() ? kDefaultModel : request.model;
  body["input"] = buildInput(request, instructions);
  if (!instructions.empty())
    body["instructions"] = instructions;
  if (request.maxTokens > 0)
    body["max_output_tokens"] = request.maxTokens;
  body["temperature"] = request.temperature;
  if (!request.tools.empty())
    body["tools"] = buildTools(request);

  PhHttpClient client("https://api.openai.com");
  client.setConnectionTimeout(10);
  client.setReadTimeout(120);
  client.setBearerToken(key);
  const PhHttpClient::Response resp =
      client.post("/v1/responses", body.dump(), "application/json");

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
  readOutput(j, text, toolCalls);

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

PhAiResponse PhCodexProvider::complete(const PhAiRequest &request) {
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

PhCliAgentConfig PhCodexProvider::cliConfig() const {
  PhCliAgentConfig config;
  config.program = "codex";
  config.protocol = PhCliAgentConfig::Protocol::CodexExecJson;
  config.authMode = PhCliAgentConfig::AuthMode::None;
  return config;
}
