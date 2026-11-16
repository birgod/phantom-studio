#include "PhOpenAIProtocol.hpp"

#include <codec/PhCodecs.hpp>

#include <algorithm>
#include <cctype>
#include <utility>

namespace {
using Json = nlohmann::json;

Json inputContent(const PhAiMessage &message) {
  Json content = Json::array();
  for (const auto &doc : message.documents)
    content.push_back(
        {{"type", "input_file"},
         {"filename", doc.name},
         {"file_data", "data:" + doc.mimeType + ";base64," + doc.base64}});
  for (const auto &image : message.images)
    content.push_back(
        {{"type", "input_image"},
         {"image_url", "data:" + image.mimeType + ";base64," + image.base64}});
  if (!message.content.empty())
    content.push_back({{"type", "input_text"}, {"text", message.content}});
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
      input.push_back(
          {{"type", "function_call_output"},
           {"call_id", message.toolCallId},
           {"output", message.images.empty() && message.documents.empty()
                          ? Json(message.content)
                          : inputContent(message)}});
      continue;
    }
    if (message.role == PhAiRole::Assistant) {
      // Preserve the order and opaque reasoning items, including text-only
      // turns.
      if (message.providerContent.is_array() &&
          !message.providerContent.empty()) {
        for (const auto &item : message.providerContent)
          input.push_back(item);
        continue;
      }
      if (!message.content.empty())
        input.push_back({{"role", "assistant"}, {"content", message.content}});
      if (message.toolCalls.is_array())
        for (const auto &call : message.toolCalls)
          input.push_back(
              {{"type", "function_call"},
               {"call_id", call.value("id", std::string())},
               {"name", call.value("name", std::string())},
               {"arguments", call.value("arguments", Json::object()).dump()},
               {"status", "completed"}});
      continue;
    }
    input.push_back(
        {{"role", "user"},
         {"content", message.images.empty() && message.documents.empty()
                         ? Json(message.content)
                         : inputContent(message)}});
  }
  return input;
}
} // namespace

nlohmann::json PhOpenAIProtocol::buildRequest(const PhAiRequest &request,
                                              const std::string &defaultModel) {
  std::string instructions;
  Json body = {{"model", request.model.empty() ? defaultModel : request.model},
               {"input", buildInput(request, instructions)},
               {"store", false},
               {"include", Json::array({"reasoning.encrypted_content"})}};
  if (!instructions.empty())
    body["instructions"] = instructions;
  if (request.maxTokens > 0)
    body["max_output_tokens"] = request.maxTokens;
  // Reasoning models reject sampling parameters; leave the default to the API.
  if (request.temperature != 1.0f)
    body["temperature"] = request.temperature;
  if (!request.tools.empty()) {
    body["tools"] = Json::array();
    for (const auto &spec : request.tools)
      body["tools"].push_back({{"type", "function"},
                               {"name", spec.name},
                               {"description", spec.description},
                               {"parameters", spec.inputSchema.is_object()
                                                  ? spec.inputSchema
                                                  : Json{{"type", "object"}}},
                               {"strict", false}});
  }
  return body;
}

PhAiResponse PhOpenAIProtocol::readResponse(const nlohmann::json &response) {
  PhAiResponse out;
  if (!response.is_object()) {
    out.errorMessage = "invalid OpenAI response body";
    return out;
  }
  try {
    if (response.contains("error") && !response["error"].is_null()) {
      out.errorMessage =
          "OpenAI: " + response["error"].value("message", "request failed");
      return out;
    }
    const std::string status = response.value("status", std::string());
    if (status != "completed") {
      out.errorMessage =
          "OpenAI response " + (status.empty() ? "missing status" : status);
      if (response.contains("incomplete_details") &&
          response["incomplete_details"].is_object())
        out.errorMessage += ": " + response["incomplete_details"].value(
                                       "reason", std::string());
      return out;
    }
    const auto &output = response.at("output");
    if (!output.is_array()) {
      out.errorMessage = "invalid OpenAI response output";
      return out;
    }
    PhAiMessage message;
    message.role = PhAiRole::Assistant;
    message.providerContent = output;
    Json calls = Json::array();
    for (const auto &item : output) {
      const std::string type = item.value("type", std::string());
      if (type == "message") {
        for (const auto &content : item.at("content")) {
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
        Json args = Json::parse(item.at("arguments").get<std::string>(),
                                nullptr, false);
        const std::string id = item.value("call_id", std::string());
        const std::string name = item.value("name", std::string());
        if (!args.is_object() || id.empty() || name.empty()) {
          out.errorMessage = "invalid OpenAI function call";
          return out;
        }
        calls.push_back(
            {{"id", id}, {"name", name}, {"arguments", std::move(args)}});
      }
    }
    if (message.content.empty() && calls.empty()) {
      out.errorMessage = "OpenAI returned no text or function calls";
      return out;
    }
    if (response.contains("usage") && response["usage"].is_object()) {
      out.promptTokens = response["usage"].value("input_tokens", 0);
      out.completionTokens = response["usage"].value("output_tokens", 0);
    }
    if (!calls.empty())
      message.toolCalls = std::move(calls);
    out.message = std::move(message);
    out.ok = true;
  } catch (const Json::exception &error) {
    out.errorMessage = std::string("invalid OpenAI response: ") + error.what();
  }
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
  if (!response.is_object() || !response.contains("text") ||
      !response["text"].is_string()) {
    out.errorMessage = "unexpected transcription response";
    return out;
  }
  out.ok = true;
  out.message.role = PhAiRole::Assistant;
  out.message.content = response["text"].get<std::string>();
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
    name[0] = static_cast<char>(std::toupper(name[0]));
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
  Json body = {{"model", model},
               {"input", request.text},
               {"voice", request.voice.empty() ? speechVoices(model).front().id
                                               : request.voice},
               {"response_format", "pcm"}};
  if (!request.instructions.empty() && !isTts1(model))
    body["instructions"] = request.instructions;
  if (request.speed != 1.0f)
    body["speed"] = std::clamp(request.speed, 0.25f, 4.0f);
  return body;
}

std::string PhOpenAIProtocol::readError(const std::string &body) {
  const Json error = Json::parse(body, nullptr, false);
  if (error.is_object() && error.contains("error") &&
      error["error"].is_object() && error["error"].contains("message") &&
      error["error"]["message"].is_string())
    return error["error"]["message"].get<std::string>();
  return body;
}
