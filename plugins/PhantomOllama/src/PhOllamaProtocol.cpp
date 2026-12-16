#include "PhOllamaProtocol.hpp"

#include <unordered_map>

namespace {
using Json = PhArchive;

Json images(const PhAiMessage &message) {
  Json out = Json::array();
  for (const auto &image : message.images)
    out.push(image.base64); // bare base64, no data: URL
  return out;
}

Json toolCalls(const PhAiMessage &message) {
  Json out = Json::array();
  for (const auto &call : message.toolCalls.elements())
    out.push(Json::object(
        {{"id", call.value("id", std::string())},
         {"function",
          Json::object(
              {{"name", call.value("name", std::string())},
               {"arguments", call.value("arguments", Json::object())}})}}));
  return out;
}
} // namespace

PhArchive PhOllamaProtocol::buildChat(const PhAiRequest &request,
                                      const std::string &model,
                                      const Options &options, bool stream) {
  // A tool's answer names its tool: older Ollama reads the name, not the id.
  std::unordered_map<std::string, std::string> toolNames;
  Json messages = Json::array();
  for (const auto &message : request.messages) {
    Json said = Json::object(
        {{"role", phAiRoleName(message.role)}, {"content", message.content}});
    if (!message.images.empty())
      said["images"] = images(message);
    if (message.role == PhAiRole::Assistant && !message.toolCalls.empty()) {
      said["tool_calls"] = toolCalls(message);
      for (const auto &call : message.toolCalls.elements())
        toolNames[call.value("id", std::string())] =
            call.value("name", std::string());
    }
    if (message.role == PhAiRole::Tool) {
      said["tool_call_id"] = message.toolCallId;
      if (const auto name = toolNames.find(message.toolCallId);
          name != toolNames.end())
        said["tool_name"] = name->second;
    }
    messages.push(std::move(said));
  }

  Json body = Json::object({{"model", model},
                            {"messages", std::move(messages)},
                            {"stream", stream},
                            {"think", options.thinking}});
  Json modelOptions = Json::object();
  if (request.temperature != 1.0f)
    modelOptions["temperature"] = request.temperature;
  if (request.maxTokens > 0)
    modelOptions["num_predict"] = request.maxTokens;
  if (options.contextLength > 0)
    modelOptions["num_ctx"] = options.contextLength;
  if (!modelOptions.empty())
    body["options"] = std::move(modelOptions);
  if (options.keepAliveMinutes < 0)
    body["keep_alive"] = -1;
  else if (options.keepAliveMinutes > 0)
    body["keep_alive"] = std::to_string(options.keepAliveMinutes) + "m";
  // Ollama holds the reply to the schema itself (a grammar).
  if (request.schema.isObject())
    body["format"] = request.schema;
  if (!request.tools.empty()) {
    Json tools = Json::array();
    for (const auto &spec : request.tools)
      tools.push(Json::object(
          {{"type", "function"},
           {"function",
            Json::object(
                {{"name", spec.name},
                 {"description", spec.description},
                 {"parameters", spec.inputSchema.isObject()
                                    ? spec.inputSchema
                                    : Json::object({{"type", "object"}})}})}}));
    body["tools"] = std::move(tools);
  }
  return body;
}

PhAiResponse PhOllamaProtocol::readChat(const PhArchive &reply) {
  PhAiResponse out;
  if (!reply.isObject()) {
    out.errorMessage = "Ollama: the reply is not JSON";
    return out;
  }
  if (reply.has("error")) {
    out.errorMessage = "Ollama: " + reply["error"].asString();
    return out;
  }
  const Json &said = reply["message"];
  out.message.role = PhAiRole::Assistant;
  out.message.content = said.value("content", std::string());
  Json calls = Json::array();
  int index = 0;
  for (const auto &call : said["tool_calls"].elements()) {
    const Json &function = call["function"];
    Json arguments = function["arguments"];
    if (arguments.isString()) // some models' templates give it as text
      arguments = Json::fromJson(arguments.asString());
    std::string id = call.value("id", std::string());
    if (id.empty()) // Ollama before 0.12 numbers none
      id = "call_" + std::to_string(index);
    ++index;
    calls.push(Json::object(
        {{"id", id},
         {"name", function.value("name", std::string())},
         {"arguments", arguments.isObject() ? arguments : Json::object()}}));
  }
  if (!calls.empty())
    out.message.toolCalls = std::move(calls);
  if (out.message.content.empty() && out.message.toolCalls.empty() &&
      reply.value("done_reason", std::string()) == "length") {
    out.errorMessage = "Ollama: the reply was cut off at its length limit";
    return out;
  }
  out.promptTokens = reply.value("prompt_eval_count", 0);
  out.completionTokens = reply.value("eval_count", 0);
  out.ok = true;
  return out;
}

void PhOllamaProtocol::Stream::line(const std::string &text) {
  bool ok = false;
  Json chunk = Json::fromJson(text, &ok);
  if (!ok)
    return;
  if (chunk.has("error")) {
    _error = chunk["error"].asString();
    return;
  }
  const Json &said = chunk["message"];
  if (const std::string delta = said.value("content", std::string());
      !delta.empty()) {
    _content += delta;
    if (_onToken)
      _onToken(delta);
  }
  for (const auto &call : said["tool_calls"].elements())
    _calls.push(call);
  _last = std::move(chunk);
}

void PhOllamaProtocol::Stream::feed(const char *data, size_t size) {
  _pending.append(data, size);
  for (size_t end = _pending.find('\n'); end != std::string::npos;
       end = _pending.find('\n')) {
    const std::string text = _pending.substr(0, end);
    _pending.erase(0, end + 1);
    if (!text.empty())
      line(text);
  }
}

PhAiResponse PhOllamaProtocol::Stream::finish() {
  if (!_pending.empty())
    line(std::exchange(_pending, {}));
  if (!_error.empty()) {
    PhAiResponse out;
    out.errorMessage = "Ollama: " + _error;
    return out;
  }
  if (!_last.isObject()) {
    PhAiResponse out;
    out.errorMessage = "Ollama: the reply ended before it began";
    return out;
  }
  Json whole = _last;
  whole["message"]["content"] = _content;
  whole["message"]["tool_calls"] = _calls;
  return readChat(whole);
}

std::string PhOllamaProtocol::errorOf(const std::string &body) {
  bool ok = false;
  const Json parsed = Json::fromJson(body, &ok);
  if (ok && parsed.isObject() && parsed["error"].isString())
    return parsed["error"].asString();
  return body;
}
