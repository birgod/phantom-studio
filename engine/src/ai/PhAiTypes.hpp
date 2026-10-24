#pragma once

#include "PhApi.hpp"
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

// Provider-neutral AI data types shared across the AI subsystem, graph nodes,
// and provider plugins. Kept JSON-friendly for transport and serialization.

enum class PhAiRole { System, User, Assistant, Tool };

PH_API const char *phAiRoleName(PhAiRole role);
PH_API PhAiRole phAiRoleFromName(const std::string &name);

// An image attached to a message for vision models. `base64` is the encoded
// image bytes (PNG/JPEG) without a "data:" prefix; `mimeType` is e.g.
// "image/png". Providers format it into their own multimodal shape.
struct PhAiImage {
  std::string mimeType;
  std::string base64;
};

// Speech to text: what was said in a recording. The recording is mono PCM at
// its own rate -- what a microphone or a clip has -- and each provider puts
// it in the form it takes (a WAV upload, 16 kHz for a local model).
// `language` (ISO-639-1, empty = let the model tell) and `prompt` (words to
// expect: names, jargon) are hints.
struct PhAiTranscriptionRequest {
  std::string model;
  std::vector<float> samples;
  int sampleRate = 0;
  std::string language;
  std::string prompt;
};

// A file attached for the model to read (a PDF). `base64` is the encoded
// bytes without a "data:" prefix. Providers that cannot read documents say so
// with supportsDocuments(), so the caller can tell the user rather than send a
// message with a hole in it.
struct PhAiDocument {
  std::string mimeType;
  std::string base64;
  std::string name;
};

// One conversation turn. toolCalls carries assistant-requested tool uses;
// toolCallId is set on Tool-result turns that answer them; images attach visual
// content to user turns for vision-capable providers.
struct PhAiMessage {
  PhAiRole role = PhAiRole::User;
  std::string content;
  nlohmann::json toolCalls; // [{ id, name, arguments }]
  std::string toolCallId;
  std::vector<PhAiImage> images;
  std::vector<PhAiDocument> documents;
  // The provider's own form of the message, sent back verbatim on the next
  // request (Claude's thinking blocks and OpenAI's reasoning items must return
  // unchanged).
  nlohmann::json providerContent;
};

PH_API nlohmann::json phAiMessageToJson(const PhAiMessage &message);
PH_API PhAiMessage phAiMessageFromJson(const nlohmann::json &json);

// A tool the model may call. inputSchema is a JSON Schema object.
struct PhAiToolSpec {
  std::string name;
  std::string description;
  nlohmann::json inputSchema;
};

// A completion request handed to a provider.
struct PhAiRequest {
  std::string model;
  std::vector<PhAiMessage> messages;
  std::vector<PhAiToolSpec> tools;
  float temperature = 1.0f;
  int maxTokens = 0; // 0 = provider default
};

// A provider's reply.
struct PhAiResponse {
  bool ok = false;
  PhAiMessage message; // assistant turn (may contain toolCalls)
  std::string errorMessage;
  int promptTokens = 0;
  int completionTokens = 0;
};
