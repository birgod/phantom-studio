#include "PhOpenAIProtocol.hpp"

#include "core/PhString.hpp"
#include <codec/PhCodecs.hpp>

#include <algorithm>
#include <utility>

namespace {
using Json = PhArchive;

Json inputContent(const PhAiMessage &message) {
  Json content = Json::array();
  for (const auto &doc : message.documents)
    content.push(Json::object(
        {{"type", "input_file"},
         {"filename", doc.name},
         {"file_data", "data:" + doc.mimeType + ";base64," + doc.base64}}));
  for (const auto &image : message.images)
    content.push(Json::object(
        {{"type", "input_image"},
         {"image_url", "data:" + image.mimeType + ";base64," + image.base64}}));
  if (!message.content.empty())
    content.push(
        Json::object({{"type", "input_text"}, {"text", message.content}}));
  return content;
}

Json buildInput(const PhAiRequest &request, std::string &instructions) {
  Json input = Json::array();
  for (const auto &message : request.messages) {
    if (message.role == PhAiRole::System) {
      if (!instructions.empty())
        instructions += "\n";
      instructions += message.content;
      continue;
    }
    if (message.role == PhAiRole::Tool) {
      input.push(Json::object(
          {{"type", "function_call_output"},
           {"call_id", message.toolCallId},
           {"output", message.images.empty() && message.documents.empty()
                          ? Json(message.content)
                          : inputContent(message)}}));
      continue;
    }
    if (message.role == PhAiRole::Assistant) {
      // Preserve the order and opaque reasoning items, including text-only
      // turns.
      if (message.providerContent.isArray() &&
          !message.providerContent.empty()) {
        for (const auto &item : message.providerContent.elements())
          input.push(item);
        continue;
      }
      if (!message.content.empty())
        input.push(Json::object(
            {{"role", "assistant"}, {"content", message.content}}));
      for (const auto &call : message.toolCalls.elements())
        input.push(Json::object(
            {{"type", "function_call"},
             {"call_id", call.value("id", std::string())},
             {"name", call.value("name", std::string())},
             {"arguments", call.value("arguments", Json::object()).toJson()},
             {"status", "completed"}}));
      continue;
    }
    input.push(Json::object(
        {{"role", "user"},
         {"content", message.images.empty() && message.documents.empty()
                         ? Json(message.content)
                         : inputContent(message)}}));
  }
  return input;
}
} // namespace

PhArchive PhOpenAIProtocol::buildRequest(const PhAiRequest &request,
                                         const std::string &defaultModel) {
  std::string instructions;
  Json body = Json::object(
      {{"model", request.model.empty() ? defaultModel : request.model},
       {"input", buildInput(request, instructions)},
       {"store", false},
       {"include", Json::array({"reasoning.encrypted_content"})}});
  if (!instructions.empty())
    body["instructions"] = instructions;
  if (request.maxTokens > 0)
    body["max_output_tokens"] = request.maxTokens;
  // Reasoning models reject sampling parameters; leave the default to the API.
  if (request.temperature != 1.0f)
    body["temperature"] = request.temperature;
  // Not strict: strict mode refuses schemas with optional members, and the
  // reply is checked against the schema afterwards anyway.
  if (request.schema.isObject())
    body["text"] =
        Json::object({{"format", Json::object({{"type", "json_schema"},
                                               {"name", "reply"},
                                               {"schema", request.schema},
                                               {"strict", false}})}});
  if (!request.tools.empty()) {
    body["tools"] = Json::array();
    for (const auto &spec : request.tools)
      body["tools"].push(Json::object(
          {{"type", "function"},
           {"name", spec.name},
           {"description", spec.description},
           {"parameters", spec.inputSchema.isObject()
                              ? spec.inputSchema
                              : Json::object({{"type", "object"}})},
           {"strict", false}}));
  }
  return body;
}

PhAiResponse PhOpenAIProtocol::readResponse(const PhArchive &response) {
  PhAiResponse out;
  if (!response.isObject()) {
    out.errorMessage = "invalid OpenAI response body";
    return out;
  }
  if (!response["error"].isNull()) {
    out.errorMessage =
        "OpenAI: " + response["error"].value("message", "request failed");
    return out;
  }
  const std::string status = response.value("status", std::string());
  if (status != "completed") {
    out.errorMessage =
        "OpenAI response " + (status.empty() ? "missing status" : status);
    if (response["incomplete_details"].isObject())
      out.errorMessage +=
          ": " + response["incomplete_details"].value("reason", std::string());
    return out;
  }
  const Json &output = response["output"];
  if (!output.isArray()) {
    out.errorMessage = "invalid OpenAI response output";
    return out;
  }
  PhAiMessage message;
  message.role = PhAiRole::Assistant;
  message.providerContent = output;
  Json calls = Json::array();
  for (const auto &item : output.elements()) {
    const std::string type = item.value("type", std::string());
    if (type == "message") {
      for (const auto &content : item["content"].elements()) {
        const std::string contentType = content.value("type", std::string());
        if (contentType == "output_text")
          message.content += content.value("text", std::string());
        else if (contentType == "refusal") {
          out.errorMessage = "OpenAI declined the request: " +
                             content.value("refusal", std::string());
          return out;
        }
      }
    } else if (type == "function_call") {
      Json args = Json::fromJson(item["arguments"].asString());
      const std::string id = item.value("call_id", std::string());
      const std::string name = item.value("name", std::string());
      if (!args.isObject() || id.empty() || name.empty()) {
        out.errorMessage = "invalid OpenAI function call";
        return out;
      }
      calls.push(Json::object(
          {{"id", id}, {"name", name}, {"arguments", std::move(args)}}));
    }
  }
  if (message.content.empty() && calls.empty()) {
    out.errorMessage = "OpenAI returned no text or function calls";
    return out;
  }
  if (response["usage"].isObject()) {
    out.promptTokens = response["usage"].value("input_tokens", 0);
    out.completionTokens = response["usage"].value("output_tokens", 0);
  }
  if (!calls.empty())
    message.toolCalls = std::move(calls);
  out.message = std::move(message);
  out.ok = true;
  return out;
}

namespace {
// Text alone as a string, which every server takes; parts only when there are
// pictures or files.
Json chatContent(const PhAiMessage &message) {
  if (message.images.empty() && message.documents.empty())
    return Json(message.content);
  Json parts = Json::array();
  for (const auto &doc : message.documents)
    parts.push(Json::object(
        {{"type", "file"},
         {"file",
          Json::object({{"filename", doc.name},
                        {"file_data", "data:" + doc.mimeType + ";base64," +
                                          doc.base64}})}}));
  for (const auto &image : message.images)
    parts.push(Json::object(
        {{"type", "image_url"},
         {"image_url",
          Json::object({{"url", "data:" + image.mimeType + ";base64," +
                                    image.base64}})}}));
  if (!message.content.empty())
    parts.push(Json::object({{"type", "text"}, {"text", message.content}}));
  return parts;
}
} // namespace

PhArchive
PhOpenAIProtocol::buildChatCompletion(const PhAiRequest &request,
                                      const std::string &defaultModel) {
  Json messages = Json::array();
  for (const auto &message : request.messages) {
    Json said = Json::object({{"role", phAiRoleName(message.role)}});
    if (message.role == PhAiRole::Tool) {
      said["tool_call_id"] = message.toolCallId;
      // A tool's pictures go after it as the user's: a tool message is text.
      said["content"] = message.content;
      messages.push(std::move(said));
      if (!message.images.empty()) {
        PhAiMessage shown{PhAiRole::User, ""};
        shown.images = message.images;
        messages.push(
            Json::object({{"role", "user"}, {"content", chatContent(shown)}}));
      }
      continue;
    }
    said["content"] = chatContent(message);
    if (message.role == PhAiRole::Assistant && !message.toolCalls.empty()) {
      Json calls = Json::array();
      for (const auto &call : message.toolCalls.elements())
        calls.push(Json::object(
            {{"id", call.value("id", std::string())},
             {"type", "function"},
             {"function",
              Json::object(
                  {{"name", call.value("name", std::string())},
                   {"arguments",
                    call.value("arguments", Json::object()).toJson()}})}}));
      said["tool_calls"] = std::move(calls);
    }
    messages.push(std::move(said));
  }
  Json body = Json::object(
      {{"model", request.model.empty() ? defaultModel : request.model},
       {"messages", std::move(messages)}});
  if (request.maxTokens > 0)
    body["max_tokens"] = request.maxTokens;
  if (request.temperature != 1.0f)
    body["temperature"] = request.temperature;
  if (request.schema.isObject())
    body["response_format"] =
        Json::object({{"type", "json_schema"},
                      {"json_schema", Json::object({{"name", "reply"},
                                                    {"schema", request.schema},
                                                    {"strict", false}})}});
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

PhAiResponse PhOpenAIProtocol::readChatCompletion(const PhArchive &response) {
  PhAiResponse out;
  if (!response.isObject()) {
    out.errorMessage = "the reply is not JSON";
    return out;
  }
  if (response["error"].isObject()) {
    out.errorMessage = response["error"].value("message", "request failed");
    return out;
  }
  const Json &choice = response["choices"][0];
  const Json &said = choice["message"];
  if (!said.isObject()) {
    out.errorMessage = "the reply has no message";
    return out;
  }
  out.message.role = PhAiRole::Assistant;
  if (said["content"].isString())
    out.message.content = said["content"].asString();
  Json calls = Json::array();
  for (const auto &call : said["tool_calls"].elements()) {
    const Json &function = call["function"];
    bool ok = false;
    Json args =
        Json::fromJson(function.value("arguments", std::string("{}")), &ok);
    if (!ok || !args.isObject()) {
      out.errorMessage = "the model called " +
                         function.value("name", std::string("a tool")) +
                         " with arguments that are not JSON";
      return out;
    }
    calls.push(Json::object({{"id", call.value("id", std::string())},
                             {"name", function.value("name", std::string())},
                             {"arguments", std::move(args)}}));
  }
  if (!calls.empty())
    out.message.toolCalls = std::move(calls);
  if (out.message.content.empty() && out.message.toolCalls.empty()) {
    out.errorMessage = choice.value("finish_reason", std::string()) == "length"
                           ? "the reply was cut off at its length limit"
                           : "the reply has no text and calls no tool";
    return out;
  }
  out.promptTokens = response["usage"].value("prompt_tokens", 0);
  out.completionTokens = response["usage"].value("completion_tokens", 0);
  out.ok = true;
  return out;
}

std::vector<std::string> PhOpenAIProtocol::transcriptionModels() {
  return {"gpt-4o-mini-transcribe", "gpt-4o-transcribe", "whisper-1"};
}

std::optional<PhOpenAIProtocol::Form> PhOpenAIProtocol::buildTranscription(
    std::span<const float> samples, int sampleRate,
    const Transcription &request, const std::string &boundary) {
  if (samples.empty() || sampleRate <= 0)
    return std::nullopt;
  PhByteArray wav;
  PhEncodeAudio({samples.data(), samples.size(), 1, sampleRate}, "wav", wav);
  const std::string audio(reinterpret_cast<const char *>(wav.data()),
                          wav.size());
  std::string body;
  auto field = [&](const std::string &name, const std::string &value) {
    body += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"" +
            name + "\"\r\n\r\n" + value + "\r\n";
  };
  field("model",
        request.model.empty() ? transcriptionModels().front() : request.model);
  field("response_format", "json");
  if (!request.language.empty())
    field("language", request.language);
  if (!request.prompt.empty())
    field("prompt", request.prompt);
  body += "--" + boundary +
          "\r\nContent-Disposition: form-data; name=\"file\"; "
          "filename=\"speech.wav\"\r\nContent-Type: audio/wav\r\n\r\n" +
          audio + "\r\n--" + boundary + "--\r\n";
  return Form{std::move(body), "multipart/form-data; boundary=" + boundary};
}

PhAiResponse PhOpenAIProtocol::readTranscription(const Json &response) {
  PhAiResponse out;
  if (!response["text"].isString()) {
    out.errorMessage = "unexpected transcription response";
    return out;
  }
  out.ok = true;
  out.message.role = PhAiRole::Assistant;
  out.message.content = response["text"].asString();
  return out;
}

namespace {
bool isTts1(const std::string &model) { return model.rfind("tts-1", 0) == 0; }
} // namespace

std::vector<std::string> PhOpenAIProtocol::speechModels() {
  return {"gpt-4o-mini-tts", "gpt-4o-mini-tts-2025-12-15", "tts-1", "tts-1-hd"};
}

std::vector<PhAiVoice>
PhOpenAIProtocol::speechVoices(const std::string &model) {
  // Marin and Cedar first: OpenAI's best, on the model that has them.
  static const char *const kAll[] = {
      "marin", "cedar", "alloy", "ash",  "ballad",  "coral", "echo",
      "fable", "nova",  "onyx",  "sage", "shimmer", "verse"};
  static const char *const kTts1[] = {"alloy", "ash",   "coral",
                                      "echo",  "fable", "nova",
                                      "onyx",  "sage",  "shimmer"};
  std::vector<PhAiVoice> voices;
  const auto add = [&](const char *id) {
    std::string name = id;
    name[0] = PhString::toAsciiUpper(name[0]);
    voices.push_back({id, name, ""});
  };
  if (isTts1(model))
    for (const char *id : kTts1)
      add(id);
  else
    for (const char *id : kAll)
      add(id);
  return voices;
}

Json PhOpenAIProtocol::buildSpeech(const Speech &request) {
  const std::string model =
      request.model.empty() ? speechModels().front() : request.model;
  Json body = Json::object(
      {{"model", model},
       {"input", request.text},
       {"voice",
        request.voice.empty() ? speechVoices(model).front().id : request.voice},
       {"response_format", "pcm"}});
  if (!request.instructions.empty() && !isTts1(model))
    body["instructions"] = request.instructions;
  if (request.speed != 1.0f)
    body["speed"] = std::clamp(request.speed, 0.25f, 4.0f);
  return body;
}

std::string PhOpenAIProtocol::readError(const std::string &body) {
  const Json error = Json::fromJson(body);
  if (error["error"]["message"].isString())
    return error["error"]["message"].asString();
  return body;
}
