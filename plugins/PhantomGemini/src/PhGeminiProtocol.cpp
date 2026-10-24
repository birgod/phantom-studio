#include "PhGeminiProtocol.hpp"
#include <PhBase64.hpp>
#include <PhWav.hpp>
#include <algorithm>
#include <unordered_map>
#include <utility>

namespace {
using Json = nlohmann::json;

Json content(const PhAiMessage &message) {
  Json parts = Json::array();
  if (!message.content.empty())
    parts.push_back({{"type", "text"}, {"text", message.content}});
  for (const auto &image : message.images)
    parts.push_back({{"type", "image"},
                     {"mime_type", image.mimeType},
                     {"data", image.base64}});
  for (const auto &document : message.documents)
    parts.push_back({{"type", "document"},
                     {"mime_type", document.mimeType},
                     {"data", document.base64}});
  return parts;
}
} // namespace

Json PhGeminiProtocol::buildRequest(const PhAiRequest &request,
                                    const std::string &defaultModel) {
  Json input = Json::array();
  std::string instructions;
  std::unordered_map<std::string, std::string> calls;
  for (const auto &message : request.messages) {
    if (message.role == PhAiRole::System) {
      if (!instructions.empty())
        instructions += '\n';
      instructions += message.content;
    } else if (message.role == PhAiRole::Tool) {
      input.push_back({{"type", "function_result"},
                       {"name", calls.at(message.toolCallId)},
                       {"call_id", message.toolCallId},
                       {"result", content(message)}});
    } else if (message.role == PhAiRole::Assistant) {
      if (message.toolCalls.is_array())
        for (const auto &call : message.toolCalls)
          calls[call.at("id").get<std::string>()] =
              call.at("name").get<std::string>();
      // Thought signatures and every generated step must return unchanged.
      if (message.providerContent.is_array() &&
          !message.providerContent.empty()) {
        for (const auto &step : message.providerContent)
          input.push_back(step);
      } else {
        if (!message.content.empty())
          input.push_back(
              {{"type", "model_output"}, {"content", content(message)}});
        if (message.toolCalls.is_array())
          for (const auto &call : message.toolCalls)
            input.push_back({{"type", "function_call"},
                             {"id", call.at("id")},
                             {"name", call.at("name")},
                             {"arguments", call.at("arguments")}});
      }
    } else {
      input.push_back({{"type", "user_input"}, {"content", content(message)}});
    }
  }
  Json body = {{"model", request.model.empty() ? defaultModel : request.model},
               {"store", false},
               {"input", std::move(input)}};
  if (!instructions.empty())
    body["system_instruction"] = instructions;
  Json generation = Json::object();
  if (request.temperature != 1.0f)
    generation["temperature"] = request.temperature;
  if (request.maxTokens > 0)
    generation["max_output_tokens"] = request.maxTokens;
  if (!generation.empty())
    body["generation_config"] = std::move(generation);
  if (!request.tools.empty()) {
    body["tools"] = Json::array();
    for (const auto &tool : request.tools)
      body["tools"].push_back({{"type", "function"},
                               {"name", tool.name},
                               {"description", tool.description},
                               {"parameters", tool.inputSchema.is_object()
                                                  ? tool.inputSchema
                                                  : Json{{"type", "object"}}}});
  }
  return body;
}

PhAiResponse PhGeminiProtocol::readResponse(const Json &response) {
  PhAiResponse out;
  try {
    if (response.contains("error") && !response["error"].is_null()) {
      out.errorMessage =
          "Gemini: " + response["error"].value("message", "request failed");
      return out;
    }
    const auto status = response.value("status", std::string());
    if (status != "completed" && status != "requires_action") {
      out.errorMessage =
          "Gemini response " + (status.empty() ? "missing status" : status);
      return out;
    }
    const auto &steps = response.at("steps");
    if (!steps.is_array()) {
      out.errorMessage = "invalid Gemini response steps";
      return out;
    }
    PhAiMessage message;
    message.role = PhAiRole::Assistant;
    message.providerContent = steps;
    Json calls = Json::array();
    for (const auto &step : steps) {
      const auto type = step.value("type", std::string());
      if (type == "model_output") {
        for (const auto &part : step.at("content"))
          if (part.value("type", std::string()) == "text")
            message.content += part.at("text").get<std::string>();
      } else if (type == "function_call") {
        const auto id = step.at("id").get<std::string>();
        const auto name = step.at("name").get<std::string>();
        const auto &args = step.at("arguments");
        if (id.empty() || name.empty() || !args.is_object()) {
          out.errorMessage = "invalid Gemini function call";
          return out;
        }
        calls.push_back({{"id", id}, {"name", name}, {"arguments", args}});
      }
    }
    if ((message.content.empty() && calls.empty()) ||
        (status == "requires_action" && calls.empty())) {
      out.errorMessage =
          "Gemini returned no text or function calls for this status";
      return out;
    }
    if (response.contains("usage") && response["usage"].is_object()) {
      out.promptTokens = response["usage"].value("total_input_tokens", 0);
      out.completionTokens = response["usage"].value("total_output_tokens", 0) +
                             response["usage"].value("total_thought_tokens", 0);
    }
    if (!calls.empty())
      message.toolCalls = std::move(calls);
    out.message = std::move(message);
    out.ok = true;
  } catch (const Json::exception &error) {
    out.errorMessage = std::string("invalid Gemini response: ") + error.what();
  }
  return out;
}

std::string PhGeminiProtocol::modelSlug(const std::string &line) {
  const auto start = line.find_first_not_of(" \t\r\n");
  if (start == std::string::npos)
    return {};
  const auto slug =
      line.substr(start, line.find_first_of(" \t\r\n", start) - start);
  if (slug.find('-') == std::string::npos ||
      slug.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-._") !=
          std::string::npos)
    return {};
  return slug;
}

std::pair<std::string, nlohmann::json>
PhGeminiProtocol::buildTranscription(const PhAiTranscriptionRequest &request,
                                     const std::string &defaultModel) {
  std::string instruction =
      "Write out what is said in this recording, word for word, in the "
      "language it is spoken in. Reply with the words only; if nothing is "
      "said, reply with nothing.";
  if (!request.language.empty())
    instruction += " It is in " + request.language + ".";
  if (!request.prompt.empty())
    instruction += " Words you may hear: " + request.prompt + ".";
  const std::string model =
      request.model.empty() ? defaultModel : request.model;
  const std::string bytes =
      phEncodeWav(request.samples.data(), request.samples.size(), 1,
                  std::max(1, request.sampleRate));
  const std::string wav = phBase64Encode(
      reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size());
  nlohmann::json body = {
      {"contents",
       nlohmann::json::array(
           {{{"parts", nlohmann::json::array({{{"text", instruction}},
                                              {{"inline_data",
                                                {{"mime_type", "audio/wav"},
                                                 {"data", wav}}}}})}}})}};
  return {"/v1beta/models/" + model + ":generateContent", std::move(body)};
}

PhAiResponse
PhGeminiProtocol::readTranscription(const nlohmann::json &response) {
  PhAiResponse out;
  const auto candidates = response.is_object()
                              ? response.value("candidates", nlohmann::json())
                              : nlohmann::json();
  if (!candidates.is_array() || candidates.empty()) {
    out.errorMessage = "unexpected transcription response";
    return out;
  }
  std::string text;
  const auto content = candidates[0].value("content", nlohmann::json::object());
  for (const auto &part : content.value("parts", nlohmann::json::array()))
    if (part.contains("text") && part["text"].is_string())
      text += part["text"].get<std::string>();
  out.ok = true;
  out.message.role = PhAiRole::Assistant;
  out.message.content = std::move(text);
  return out;
}
