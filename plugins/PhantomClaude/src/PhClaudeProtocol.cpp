#include "PhClaudeProtocol.hpp"

#include <cstdlib>
#include <string_view>

namespace {
using Json = PhArchive;

constexpr int kDefaultMaxTokens = 16000;

// What a model's thinking asks of a request, told from its name:
// claude-<family>-<major>[-<minor>][-<date>].
struct Thinking {
  // Its thinking holds only in the conversation it was thought in: from 5.1.
  bool bound = false;
  // What it says between tool calls comes as thinking, empty unless asked for.
  bool writesUpdates = false;
};

Thinking thinkingOf(const std::string &model) {
  constexpr std::string_view kPrefix = "claude-";
  if (!model.starts_with(kPrefix))
    return {};
  const size_t dash = model.find('-', kPrefix.size());
  if (dash == std::string::npos)
    return {};
  const std::string family =
      model.substr(kPrefix.size(), dash - kPrefix.size());
  char *rest = nullptr;
  const long major = std::strtol(model.c_str() + dash + 1, &rest, 10);
  long minor = *rest == '-' ? std::strtol(rest + 1, nullptr, 10) : 0;
  if (minor >= 100) // a date
    minor = 0;
  Thinking thinking;
  thinking.bound = major > 5 || (major == 5 && minor >= 1);
  thinking.writesUpdates =
      family != "haiku" &&
      (thinking.bound || (family == "fable" && major == 5));
  return thinking;
}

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
    } else if (m.role == PhAiRole::User &&
               (!m.images.empty() || !m.documents.empty())) {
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
      messages.push(Json::object({{"role", "user"}, {"content", content}}));
    } else {
      const char *role = m.role == PhAiRole::Assistant ? "assistant" : "user";
      messages.push(Json::object({{"role", role}, {"content", m.content}}));
    }
  }

  flush();
  return messages;
}

} // namespace

const std::vector<std::string> &PhClaudeProtocol::knownModels() {
  static const std::vector<std::string> models = {
      "claude-fable-5-2",  "claude-fable-5-1",  "claude-fable-5",
      "claude-opus-5-6",   "claude-opus-5-5",   "claude-opus-5",
      "claude-opus-4-8",   "claude-opus-4-7",   "claude-opus-4-6",
      "claude-sonnet-5-6", "claude-sonnet-5-5", "claude-sonnet-5",
      "claude-sonnet-4-6", "claude-haiku-5-5",  "claude-haiku-4-5"};
  return models;
}

PhArchive PhClaudeProtocol::buildRequest(const PhAiRequest &request,
                                         const std::string &defaultModel) {
  const std::string model =
      request.model.empty() ? defaultModel : request.model;
  std::string system;
  Json body;
  body["model"] = model;
  // The API takes no sampling parameters: request.temperature is not sent.
  body["max_tokens"] =
      request.maxTokens > 0 ? request.maxTokens : kDefaultMaxTokens;
  // If a safety classifier declines, the API answers with another model
  // instead of an empty turn.
  body["fallbacks"] = "default";
  body["messages"] = buildMessages(request, system);
  if (!system.empty())
    body["system"] = system;

  if (const Thinking asks = thinkingOf(model);
      asks.bound || asks.writesUpdates) {
    Json thinking = Json::object({{"type", "adaptive"}});
    // A conversation here does not only grow: old pictures leave it, and its
    // system prompt follows the scene and what was retrieved. Thinking from
    // before such a change is dropped rather than the request refused.
    if (asks.bound)
      thinking["block_binding"] =
          Json::object({{"prefix_mismatch_behavior", "drop_block"}});
    if (asks.writesUpdates)
      thinking["display"] = "updates";
    body["thinking"] = thinking;
  }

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
  return body;
}

std::string PhClaudeProtocol::betaHeader(const std::string &model) {
  std::string betas = "server-side-fallback-2026-07-01";
  const Thinking asks = thinkingOf(model);
  if (asks.bound)
    betas += ",thinking-binding-controls-2026-08-01";
  if (asks.writesUpdates)
    betas += ",thinking-display-updates-2026-08-18";
  return betas;
}

bool PhClaudeProtocol::missedSchema(const PhArchive &response) {
  return response.value("stop_reason", std::string()) ==
         "schema_enforcement_failed";
}

PhAiResponse PhClaudeProtocol::readResponse(const PhArchive &response) {
  PhAiResponse out;
  if (!response.isObject()) {
    out.errorMessage = "invalid response body";
    return out;
  }

  const std::string stop = response.value("stop_reason", std::string());
  if (stop == "refusal") {
    const Json details = response.value("stop_details", Json::object());
    out.errorMessage = "Claude declined the request" +
                       (details.value("explanation", Json()).isString()
                            ? ": " + details["explanation"].asString()
                            : std::string());
    return out;
  }
  if (missedSchema(response)) {
    out.errorMessage = "Claude's reply did not come to fit the schema";
    return out;
  }

  const bool callsTools = stop == "tool_use";
  std::string text;
  bool afterUpdate = false;
  Json toolCalls = Json::array();
  for (const auto &block : response["content"].elements()) {
    const std::string type = block.value("type", std::string());
    if (type == "text") {
      if (afterUpdate)
        text += "\n\n";
      afterUpdate = false;
      text += block.value("text", std::string());
    } else if (type == "thinking" && callsTools) {
      // Only an update has text: what it says on its way to the next tool.
      const std::string update = block.value("thinking", std::string());
      if (update.empty())
        continue;
      text += (text.empty() ? "" : "\n\n") + update;
      afterUpdate = true;
    } else if (type == "tool_use") {
      toolCalls.push(
          Json::object({{"id", block.value("id", std::string())},
                        {"name", block.value("name", std::string())},
                        {"arguments", block.value("input", Json::object())}}));
    }
  }
  // A call cut off half way can still read as a whole one.
  if (!toolCalls.empty() && !callsTools) {
    out.errorMessage =
        "Claude stopped in the middle of a tool call (" + stop + ")";
    return out;
  }

  out.ok = true;
  out.message.role = PhAiRole::Assistant;
  out.message.content = text;
  out.message.providerContent = response.value("content", Json::array());
  if (!toolCalls.empty())
    out.message.toolCalls = toolCalls;
  if (response.has("usage")) {
    out.promptTokens = response["usage"].value("input_tokens", 0);
    out.completionTokens = response["usage"].value("output_tokens", 0);
  }
  return out;
}
