#include "PhOpenAIProvider.hpp"
#include "PhOpenAISettings.hpp"
#include <PhCliAgent.hpp>
#include <PhHttpClient.hpp>
#include <PhProcess.hpp>
#include <PhSettingsServer.hpp>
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

std::string configuredModel() {
  if (const auto *settings = PhSettingsServer::section<PhOpenAISettings>();
      settings && !settings->model.empty())
    return settings->model;
  return kDefaultModel;
}
constexpr const char *kEmbeddingModel = "text-embedding-3-small";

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

    if (!m.images.empty()) {
      Json content = Json::array();
      if (!m.content.empty())
        content.push_back({{"type", "input_text"}, {"text", m.content}});
      for (const auto &img : m.images)
        content.push_back(
            {{"type", "input_image"},
             {"image_url", "data:" + img.mimeType + ";base64," + img.base64}});
      input.push_back({{"role", roleName(m.role)}, {"content", content}});
    } else {
      input.push_back({{"role", roleName(m.role)}, {"content", m.content}});
    }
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

std::vector<std::string> uniqueSortedModels(std::vector<std::string> models,
                                            const std::string &fallback) {
  if (!fallback.empty())
    models.push_back(fallback);
  std::sort(models.begin(), models.end());
  models.erase(std::unique(models.begin(), models.end()), models.end());
  return models;
}

std::vector<std::string> readCodexAppServerModels(const std::string &program) {
  PhProcess proc;
  if (!proc.start(program.empty() ? "codex" : program, {"app-server"}))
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
  if (key.empty())
    return {configuredModel()};

  PhHttpClient client("https://api.openai.com");
  client.setConnectionTimeout(5);
  client.setReadTimeout(20);
  client.setBearerToken(key);
  const PhHttpClient::Response resp = client.get("/v1/models");
  if (!resp.ok())
    return {kDefaultModel};

  const Json j = Json::parse(resp.body, nullptr, false);
  if (j.is_discarded())
    return {kDefaultModel};

  std::vector<std::string> models;
  for (const auto &item : j.value("data", Json::array())) {
    const std::string id = item.value("id", std::string());
    if (!id.empty())
      models.push_back(id);
  }
  return uniqueSortedModels(std::move(models), kDefaultModel);
}

PhAiResponse PhOpenAIProvider::complete(const PhAiRequest &request) {
  PhAiResponse out;

  const std::string key = openAiKey();
  if (key.empty()) {
    out.errorMessage = "No OpenAI API key: set it in settings, or in the "
                       "OPENAI_API_KEY environment variable";
    return out;
  }

  std::string instructions;
  Json body;
  body["model"] = request.model.empty() ? configuredModel() : request.model;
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

std::vector<float> PhOpenAIProvider::embed(const std::string &text) {
  const std::string key = openAiKey();
  if (key.empty())
    return {};

  Json body;
  body["model"] = kEmbeddingModel;
  body["input"] = text;

  PhHttpClient client("https://api.openai.com");
  client.setConnectionTimeout(10);
  client.setReadTimeout(120);
  client.setBearerToken(key);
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

std::string PhCodexProvider::defaultModel() const { return {}; }

std::vector<std::string> PhCodexProvider::modelNames() const {
  std::vector<std::string> models =
      readCodexAppServerModels(cliConfig().program);
  return models.empty() ? std::vector<std::string>{"gpt-5.5"}
                        : std::move(models);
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
